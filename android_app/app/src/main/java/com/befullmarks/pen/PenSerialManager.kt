package com.befullmarks.pen

import android.app.PendingIntent
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.hardware.usb.UsbDevice
import android.hardware.usb.UsbManager
import android.os.Build
import androidx.core.content.ContextCompat
import androidx.core.content.IntentCompat
import com.hoho.android.usbserial.driver.UsbSerialDriver
import com.hoho.android.usbserial.driver.UsbSerialPort
import com.hoho.android.usbserial.driver.UsbSerialProber
import java.io.IOException
import java.util.concurrent.Executors
import java.util.concurrent.atomic.AtomicBoolean
import java.util.concurrent.atomic.AtomicInteger

/**
 * Manages USB CDC serial communication with the ESP32-C3 / RP2040 cuff MCU using SPV5 frames.
 */
class PenSerialManager(
    private val context: Context,
    private val onStatus: (connected: Boolean, text: String) -> Unit,
    private val onFrame: (cmd: Int, payload: ByteArray) -> Unit,
    private val onLog: (String) -> Unit,
) {
    companion object {
        private const val ACTION_USB_SERIAL_PERM = "com.befullmarks.pen.USB_SERIAL_PERMISSION"
        private const val BAUD_RATE = 921600
    }

    private val usbManager = context.getSystemService(Context.USB_SERVICE) as UsbManager
    private val writeLock = Any()
    private val stateLock = Any()
    private val running = AtomicBoolean(false)
    private val connectionGen = AtomicInteger(0)
    private val writeExecutor = Executors.newSingleThreadExecutor { r ->
        Thread(r, "Spv5SerialWriter").apply { isDaemon = true }
    }

    @Volatile
    private var serialPort: UsbSerialPort? = null
    private var readerThread: Thread? = null
    private var receiverRegistered = false

    private val permReceiver = object : BroadcastReceiver() {
        override fun onReceive(ctx: Context?, intent: Intent?) {
            if (intent == null) return
            when (intent.action) {
                ACTION_USB_SERIAL_PERM -> {
                    val granted = intent.getBooleanExtra(UsbManager.EXTRA_PERMISSION_GRANTED, false)
                    val dev = IntentCompat.getParcelableExtra(intent, UsbManager.EXTRA_DEVICE, UsbDevice::class.java)
                    if (granted && dev != null) {
                        onLog("串口 USB 权限已授权，正在打开...")
                        scanAndConnect()
                    } else {
                        onStatus(false, "未连接（串口 USB 权限被拒绝）")
                    }
                }
                UsbManager.ACTION_USB_DEVICE_DETACHED -> {
                    val dev = IntentCompat.getParcelableExtra(intent, UsbManager.EXTRA_DEVICE, UsbDevice::class.java)
                    if (dev != null && serialPort?.driver?.device?.deviceId == dev.deviceId) {
                        onLog("笔身串口 USB 已拔出")
                        disconnect()
                    }
                }
            }
        }
    }

    fun start() {
        if (!receiverRegistered) {
            val filter = IntentFilter().apply {
                addAction(ACTION_USB_SERIAL_PERM)
                addAction(UsbManager.ACTION_USB_DEVICE_DETACHED)
            }
            ContextCompat.registerReceiver(context, permReceiver, filter, ContextCompat.RECEIVER_NOT_EXPORTED)
            receiverRegistered = true
        }
        scanAndConnect()
    }

    fun isConnected(): Boolean = serialPort != null && running.get()

    fun scanAndConnect() {
        if (isConnected()) return
        val drivers = UsbSerialProber.getDefaultProber().findAllDrivers(usbManager)
        if (drivers.isEmpty()) {
            onStatus(false, "未检测到 ESP32-C3 / RP2040 串口")
            return
        }
        val driver = pickPreferredDriver(drivers)
        val device = driver.device
        if (!usbManager.hasPermission(device)) {
            onStatus(false, "等待用户授权串口 USB...")
            val flags = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) PendingIntent.FLAG_MUTABLE else 0
            val intent = Intent(ACTION_USB_SERIAL_PERM).setPackage(context.packageName)
            val pi = PendingIntent.getBroadcast(context, 0, intent, flags)
            usbManager.requestPermission(device, pi)
            return
        }
        openDriver(driver)
    }

    private fun pickPreferredDriver(drivers: List<UsbSerialDriver>): UsbSerialDriver {
        return drivers.firstOrNull { d ->
            val vid = d.device.vendorId
            vid == 0x303A || vid == 0x2E8A
        } ?: drivers.first()
    }

    private fun openDriver(driver: UsbSerialDriver) {
        disconnect()
        val conn = usbManager.openDevice(driver.device)
        if (conn == null) {
            onStatus(false, "打开串口设备失败")
            return
        }
        val port = driver.ports.firstOrNull()
        if (port == null) {
            conn.close()
            onStatus(false, "设备无可用串口通道")
            return
        }
        try {
            port.open(conn)
            port.setParameters(BAUD_RATE, 8, UsbSerialPort.STOPBITS_1, UsbSerialPort.PARITY_NONE)
            port.dtr = true
            port.rts = true
        } catch (exc: Exception) {
            try {
                port.close()
            } catch (_: Exception) {
            }
            onStatus(false, "串口初始化失败: ${exc.message}")
            return
        }

        val gen = synchronized(stateLock) {
            val nextGen = connectionGen.incrementAndGet()
            serialPort = port
            running.set(true)
            nextGen
        }
        onStatus(true, "已连接 (${driver.device.productName ?: "ESP32-C3"})")
        onLog("串口已就绪: VID=0x${driver.device.vendorId.toString(16)}, 921600bps")

        val localDecoder = Spv5Protocol.FrameDecoder(
            onFrame = { cmd, payload -> onFrame(cmd, payload) },
            onError = { msg -> onLog("[串口帧告警] $msg") },
        )
        readerThread = Thread({
            val buf = ByteArray(4096)
            while (running.get() && connectionGen.get() == gen) {
                try {
                    val n = port.read(buf, 300)
                    if (n > 0) {
                        localDecoder.feed(buf, n)
                    }
                } catch (exc: IOException) {
                    if (running.get() && connectionGen.get() == gen) {
                        onLog("串口读取中断: ${exc.message}")
                        disconnect(expectedGen = gen)
                    }
                    break
                } catch (exc: Exception) {
                    if (running.get() && connectionGen.get() == gen) {
                        onLog("串口异常: ${exc.message}")
                    }
                }
            }
        }, "Spv5SerialReader-$gen").apply { start() }
    }

    fun sendFrameAsync(cmd: Int, payload: ByteArray = ByteArray(0)) {
        if (!writeExecutor.isShutdown) {
            writeExecutor.execute { sendFrame(cmd, payload) }
        }
    }

    fun sendFrame(cmd: Int, payload: ByteArray = ByteArray(0)): Boolean {
        val port = serialPort ?: return false
        val frame = Spv5Protocol.packFrame(cmd, payload)
        return try {
            synchronized(writeLock) {
                port.write(frame, 4000)
            }
            true
        } catch (exc: Exception) {
            onLog("串口发送失败: ${exc.message}")
            false
        }
    }

    fun disconnect(expectedGen: Int? = null) {
        val portToClose = synchronized(stateLock) {
            if (expectedGen != null && connectionGen.get() != expectedGen) {
                return
            }
            connectionGen.incrementAndGet()
            running.set(false)
            val prev = serialPort
            serialPort = null
            prev
        }
        if (portToClose != null) {
            try {
                portToClose.close()
            } catch (_: Exception) {
            }
        }
        onStatus(false, "未连接")
    }

    fun release() {
        disconnect()
        if (receiverRegistered) {
            try {
                context.unregisterReceiver(permReceiver)
            } catch (_: Exception) {
            }
            receiverRegistered = false
        }
        writeExecutor.shutdownNow()
    }
}
