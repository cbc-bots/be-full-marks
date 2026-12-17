package com.befullmarks.pen

import android.Manifest
import android.content.Intent
import android.content.pm.PackageManager
import android.os.Build
import android.os.Bundle
import android.text.InputType
import android.view.SurfaceHolder
import android.view.SurfaceView
import android.view.View
import android.widget.AdapterView
import android.widget.ArrayAdapter
import android.widget.Button
import android.widget.CheckBox
import android.widget.EditText
import android.widget.ImageView
import android.widget.Spinner
import android.widget.TextView
import android.widget.Toast
import androidx.activity.result.contract.ActivityResultContracts
import androidx.appcompat.app.AppCompatActivity
import androidx.core.content.ContextCompat
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.suspendCancellableCoroutine
import kotlinx.coroutines.withContext
import kotlinx.coroutines.withTimeout
import java.io.File
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale
import java.util.concurrent.atomic.AtomicBoolean
import kotlin.coroutines.resume
import kotlin.coroutines.resumeWithException

class MainActivity : AppCompatActivity() {

    private lateinit var tvSerialStatus: TextView
    private lateinit var tvCameraStatus: TextView
    private lateinit var btnReconnectUsb: Button
    private lateinit var btnToggleService: Button
    private lateinit var surfacePreview: SurfaceView
    private lateinit var btnManualCapture: Button
    private lateinit var btnSendTestOleb: Button
    private lateinit var spPreset: Spinner
    private lateinit var etApiKey: EditText
    private lateinit var cbShowKey: CheckBox
    private lateinit var etBaseUrl: EditText
    private lateinit var etModel: EditText
    private lateinit var spRotate: Spinner
    private lateinit var cbMockMode: CheckBox
    private lateinit var btnSaveConfig: Button
    private lateinit var ivOledPreview: ImageView
    private lateinit var tvLastAnswer: TextView
    private lateinit var tvLog: TextView

    private lateinit var serialManager: PenSerialManager
    private lateinit var uvcController: UvcCameraController

    private val appScope = CoroutineScope(SupervisorJob() + Dispatchers.Main)
    private val captureBusy = AtomicBoolean(false)
    private val logLines = ArrayDeque<String>(24)
    private var lastAnswerText = "V5 手机直连就绪：按笔身按键 1 拍照解题。"
    private var presetSpinnerReady = false

    private val permissionLauncher = registerForActivityResult(
        ActivityResultContracts.RequestMultiplePermissions(),
    ) { _ ->
        reconnectAllUsb()
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        setContentView(R.layout.activity_main)

        bindViews()
        setupConfigForm()
        setupUsbControllers()
        requestNeededPermissions()
    }

    override fun onNewIntent(intent: Intent) {
        super.onNewIntent(intent)
        setIntent(intent)
        appendLog("收到 USB 插入事件，刷新设备...")
        reconnectAllUsb()
    }

    override fun onDestroy() {
        if (PenBridgeService.isRunning) {
            PenBridgeService.stop(this)
        }
        appScope.cancel()
        serialManager.release()
        uvcController.release()
        super.onDestroy()
    }

    private fun bindViews() {
        tvSerialStatus = findViewById(R.id.tvSerialStatus)
        tvCameraStatus = findViewById(R.id.tvCameraStatus)
        btnReconnectUsb = findViewById(R.id.btnReconnectUsb)
        btnToggleService = findViewById(R.id.btnToggleService)
        surfacePreview = findViewById(R.id.surfacePreview)
        btnManualCapture = findViewById(R.id.btnManualCapture)
        btnSendTestOleb = findViewById(R.id.btnSendTestOleb)
        spPreset = findViewById(R.id.spPreset)
        etApiKey = findViewById(R.id.etApiKey)
        cbShowKey = findViewById(R.id.cbShowKey)
        etBaseUrl = findViewById(R.id.etBaseUrl)
        etModel = findViewById(R.id.etModel)
        spRotate = findViewById(R.id.spRotate)
        cbMockMode = findViewById(R.id.cbMockMode)
        btnSaveConfig = findViewById(R.id.btnSaveConfig)
        ivOledPreview = findViewById(R.id.ivOledPreview)
        tvLastAnswer = findViewById(R.id.tvLastAnswer)
        tvLog = findViewById(R.id.tvLog)

        btnReconnectUsb.setOnClickListener { reconnectAllUsb() }
        btnToggleService.setOnClickListener { toggleForegroundService() }
        btnManualCapture.setOnClickListener {
            appScope.launch { runCapturePipeline(fontSize = 14, hd = false, replyToPen = serialManager.isConnected()) }
        }
        btnSendTestOleb.setOnClickListener { sendTestOlebToPen() }
        btnSaveConfig.setOnClickListener { saveCurrentConfig(showToast = true) }

        cbShowKey.setOnCheckedChangeListener { _, checked ->
            etApiKey.inputType = if (checked) {
                InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_VARIATION_VISIBLE_PASSWORD
            } else {
                InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_VARIATION_PASSWORD
            }
            etApiKey.setSelection(etApiKey.text?.length ?: 0)
        }
    }

    private fun setupConfigForm() {
        val cfg = SettingsStore.load(this)

        val presetLabels = SettingsStore.PRESETS.map { it.label }
        spPreset.adapter = ArrayAdapter(this, android.R.layout.simple_spinner_dropdown_item, presetLabels)
        spPreset.setSelection(cfg.presetIndex, false)
        spPreset.onItemSelectedListener = object : AdapterView.OnItemSelectedListener {
            override fun onItemSelected(parent: AdapterView<*>?, view: View?, pos: Int, id: Long) {
                if (!presetSpinnerReady) {
                    presetSpinnerReady = true
                    return
                }
                val preset = SettingsStore.PRESETS[pos]
                if (preset.baseUrl.isNotEmpty()) {
                    etBaseUrl.setText(preset.baseUrl)
                    etModel.setText(preset.model)
                }
            }

            override fun onNothingSelected(parent: AdapterView<*>?) {}
        }

        val rotateOptions = listOf("0° (不旋转)", "90° (顺时针)", "180°", "270° (逆时针)")
        val rotateValues = listOf(0, 90, 180, 270)
        spRotate.adapter = ArrayAdapter(this, android.R.layout.simple_spinner_dropdown_item, rotateOptions)
        spRotate.setSelection(rotateValues.indexOf(cfg.rotateDeg).coerceAtLeast(0), false)

        etApiKey.setText(cfg.apiKey)
        etBaseUrl.setText(cfg.baseUrl)
        etModel.setText(cfg.model)
        cbMockMode.isChecked = cfg.mockMode
        updateServiceButtonLabel()
    }

    private fun currentFormConfig(): AppConfig {
        val rotateValues = listOf(0, 90, 180, 270)
        return AppConfig(
            presetIndex = spPreset.selectedItemPosition.coerceIn(0, SettingsStore.PRESETS.lastIndex),
            baseUrl = etBaseUrl.text.toString().trim(),
            apiKey = etApiKey.text.toString().trim(),
            model = etModel.text.toString().trim(),
            rotateDeg = rotateValues.getOrElse(spRotate.selectedItemPosition) { 0 },
            mockMode = cbMockMode.isChecked,
        )
    }

    private fun saveCurrentConfig(showToast: Boolean): AppConfig {
        val cfg = currentFormConfig()
        SettingsStore.save(this, cfg)
        if (showToast) {
            Toast.makeText(this, "配置已保存", Toast.LENGTH_SHORT).show()
            appendLog("已保存配置: model=${cfg.model}, mock=${cfg.mockMode}, rot=${cfg.rotateDeg}°")
        }
        return cfg
    }

    private fun setupUsbControllers() {
        serialManager = PenSerialManager(
            context = this,
            onStatus = { connected, text ->
                runOnUiThread {
                    tvSerialStatus.text = "笔身串口 (ESP32-C3): $text"
                    tvSerialStatus.setTextColor(if (connected) 0xFF047857.toInt() else 0xFF374151.toInt())
                }
            },
            onFrame = { cmd, payload -> handlePenFrame(cmd, payload) },
            onLog = { msg -> appendLog(msg) },
        )

        uvcController = UvcCameraController(
            this,
            object : UvcCameraController.StatusListener {
                override fun onCameraStatusChanged(ready: Boolean, text: String) {
                    runOnUiThread {
                        tvCameraStatus.text = "UVC 摄像头: $text"
                        tvCameraStatus.setTextColor(if (ready) 0xFF047857.toInt() else 0xFF374151.toInt())
                    }
                }

                override fun onLog(message: String) {
                    appendLog(message)
                }
            },
        )

        surfacePreview.holder.addCallback(object : SurfaceHolder.Callback {
            override fun surfaceCreated(holder: SurfaceHolder) {
                uvcController.bindSurface(holder.surface)
            }

            override fun surfaceChanged(holder: SurfaceHolder, format: Int, width: Int, height: Int) {}

            override fun surfaceDestroyed(holder: SurfaceHolder) {
                uvcController.unbindSurface(holder.surface)
            }
        })

        serialManager.start()
        uvcController.scanExistingDevices()
    }

    private fun reconnectAllUsb() {
        serialManager.scanAndConnect()
        uvcController.scanExistingDevices()
    }

    private fun requestNeededPermissions() {
        val req = mutableListOf<String>()
        if (ContextCompat.checkSelfPermission(this, Manifest.permission.CAMERA) != PackageManager.PERMISSION_GRANTED) {
            req.add(Manifest.permission.CAMERA)
        }
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU &&
            ContextCompat.checkSelfPermission(this, Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED
        ) {
            req.add(Manifest.permission.POST_NOTIFICATIONS)
        }
        if (req.isNotEmpty()) {
            permissionLauncher.launch(req.toTypedArray())
        }
    }

    private fun toggleForegroundService() {
        try {
            if (PenBridgeService.isRunning) {
                PenBridgeService.stop(this)
                appendLog("已停止后台保活服务")
            } else {
                PenBridgeService.start(this)
                appendLog("已开启后台保活服务（息屏可用）")
            }
        } catch (exc: Exception) {
            appendLog("切换保活服务失败: ${exc.message}")
        }
        updateServiceButtonLabel()
    }

    private fun updateServiceButtonLabel() {
        btnToggleService.text = if (PenBridgeService.isRunning) "关闭后台保活" else "开启后台保活"
    }

    private fun handlePenFrame(cmd: Int, payload: ByteArray) {
        when (cmd) {
            Spv5Protocol.CMD_PING -> {
                val cfg = SettingsStore.load(this)
                val tag = "OK|${cfg.model.take(14)}"
                serialManager.sendFrameAsync(Spv5Protocol.CMD_PONG, tag.toByteArray(Charsets.UTF_8))
                appendLog("收到笔端 PING -> 回复 PONG ($tag)")
            }

            Spv5Protocol.CMD_RENDER -> {
                val fontSize = if (payload.isNotEmpty()) (payload[0].toInt() and 0xFF).coerceIn(10, 16) else 14
                appScope.launch {
                    val res = withContext(Dispatchers.Default) {
                        OlebRenderer.render(this@MainActivity, lastAnswerText, fontSize)
                    }
                    ivOledPreview.setImageBitmap(res.previewBitmap)
                    val sent = withContext(Dispatchers.IO) {
                        serialManager.sendFrame(Spv5Protocol.CMD_OLEB_OK, res.olebBytes)
                    }
                    appendLog("切字号 ${fontSize}px -> 回传 OLEB ${res.olebBytes.size}B, 发送=${if (sent) "成功" else "失败"}")
                }
            }

            Spv5Protocol.CMD_TRIGGER_CAPTURE -> {
                val fontSize = if (payload.isNotEmpty()) (payload[0].toInt() and 0xFF).coerceIn(10, 16) else 14
                val hd = payload.size >= 2 && payload[1].toInt() != 0
                appendLog("收到笔端拍照触发 (font=${fontSize}px, hd=$hd)")
                appScope.launch {
                    runCapturePipeline(fontSize = fontSize, hd = hd, replyToPen = true)
                }
            }

            else -> {
                appendLog("忽略未知命令 0x${cmd.toString(16)}")
            }
        }
    }

    private suspend fun runCapturePipeline(fontSize: Int, hd: Boolean, replyToPen: Boolean) {
        if (!captureBusy.compareAndSet(false, true)) {
            appendLog("上一题仍在处理中，忽略重复触发")
            return
        }
        val cfg = saveCurrentConfig(showToast = false)
        try {
            val useMock = cfg.mockMode && !uvcController.isReady()
            if (!useMock) {
                val switched = withContext(Dispatchers.IO) {
                    uvcController.applyHdMode(hd)
                }
                if (switched) {
                    delay(250L)
                }
            }
            val rawJpeg: ByteArray = withContext(Dispatchers.IO) {
                if (useMock) {
                    VlmClient.makeMockJpeg()
                } else {
                    captureUvcWithTimeout()
                }
            }
            appendLog("抓拍完成 (${rawJpeg.size / 1024}KB)，正在预处理并请求 ${cfg.model}...")

            val (answer, latencyMs) = withContext(Dispatchers.IO) {
                val processed = VlmClient.preprocessJpeg(rawJpeg, cfg.rotateDeg)
                VlmClient.solveQuestion(processed, cfg)
            }
            lastAnswerText = answer

            val rendered = withContext(Dispatchers.Default) {
                OlebRenderer.render(this@MainActivity, answer, fontSize)
            }
            ivOledPreview.setImageBitmap(rendered.previewBitmap)
            tvLastAnswer.text = answer

            if (replyToPen) {
                val ok = withContext(Dispatchers.IO) {
                    serialManager.sendFrame(Spv5Protocol.CMD_OLEB_OK, rendered.olebBytes)
                }
                appendLog("完成 (${latencyMs}ms) -> OLEB ${rendered.olebBytes.size}B, 发送=${if (ok) "成功" else "未连接"}")
            } else {
                appendLog("手机端识别完成 (${latencyMs}ms), OLED 预览 ${rendered.width}x${rendered.height}")
            }
        } catch (exc: Exception) {
            if (exc is CancellationException) throw exc
            val msg = exc.message ?: exc.javaClass.simpleName
            appendLog("处理失败: $msg")
            tvLastAnswer.text = "失败: $msg"
            if (replyToPen) {
                withContext(Dispatchers.IO) {
                    serialManager.sendFrame(Spv5Protocol.CMD_ERR, Spv5Protocol.sanitizeErrorPayload(msg))
                }
            }
        } finally {
            captureBusy.set(false)
        }
    }

    private suspend fun captureUvcWithTimeout(): ByteArray = withTimeout(6_000L) {
        suspendCancellableCoroutine { cont ->
            val tmp = File(cacheDir, "uvc_${System.currentTimeMillis()}.jpg")
            uvcController.captureJpeg(
                tmp,
                object : UvcCameraController.CaptureCallback {
                    override fun onSuccess(jpegBytes: ByteArray) {
                        if (cont.isActive) cont.resume(jpegBytes)
                    }

                    override fun onFailure(reason: String) {
                        if (cont.isActive) cont.resumeWithException(IllegalStateException(reason))
                    }
                },
            )
        }
    }

    private fun sendTestOlebToPen() {
        val text = "[1] 测试成功：vivo S60 直连笔端 OLED 正常！\n[2] P = 1/6 (按按键1拍照)"
        lastAnswerText = text
        appScope.launch {
            val res = withContext(Dispatchers.Default) {
                OlebRenderer.render(this@MainActivity, text, 14)
            }
            ivOledPreview.setImageBitmap(res.previewBitmap)
            tvLastAnswer.text = text
            val sent = withContext(Dispatchers.IO) {
                serialManager.sendFrame(Spv5Protocol.CMD_OLEB_OK, res.olebBytes)
            }
            appendLog("发送测试 OLEB (${res.olebBytes.size}B) -> ${if (sent) "已送达笔端" else "串口未连接（仅本地预览）"}")
        }
    }

    private fun appendLog(msg: String) {
        val ts = SimpleDateFormat("HH:mm:ss", Locale.getDefault()).format(Date())
        runOnUiThread {
            if (logLines.size >= 16) logLines.removeFirst()
            logLines.addLast("[$ts] $msg")
            tvLog.text = logLines.joinToString("\n")
        }
    }
}
