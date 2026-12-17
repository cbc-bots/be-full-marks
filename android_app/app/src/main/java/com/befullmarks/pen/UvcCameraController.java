package com.befullmarks.pen;

import android.content.Context;
import android.hardware.usb.UsbConstants;
import android.hardware.usb.UsbDevice;
import android.hardware.usb.UsbInterface;
import android.hardware.usb.UsbManager;
import android.view.Surface;

import androidx.annotation.NonNull;
import androidx.annotation.Nullable;

import com.herohan.uvcapp.CameraHelper;
import com.herohan.uvcapp.ICameraHelper;
import com.herohan.uvcapp.ImageCapture;
import com.serenegiant.usb.Size;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.util.List;
import java.util.concurrent.atomic.AtomicBoolean;

/**
 * Java wrapper around UVCAndroid CameraHelper so non-root Android phones can grab UVC JPEG frames
 * without claiming the ESP32-C3 USB CDC serial device on the same SL2.1A Hub.
 */
public class UvcCameraController {

    public interface StatusListener {
        void onCameraStatusChanged(boolean ready, @NonNull String text);
        void onLog(@NonNull String message);
    }

    public interface CaptureCallback {
        void onSuccess(@NonNull byte[] jpegBytes);
        void onFailure(@NonNull String reason);
    }

    private static final int UVC_VS_FRAME_MJPEG = 7;

    private final Context context;
    private final StatusListener listener;
    private final ICameraHelper cameraHelper;
    private final AtomicBoolean captureInFlight = new AtomicBoolean(false);

    private Surface previewSurface;
    private UsbDevice activeDevice;
    private volatile boolean cameraReady = false;
    private volatile boolean hdMode = false;
    private volatile Size currentSize = null;

    public UvcCameraController(@NonNull Context context, @NonNull StatusListener listener) {
        this.context = context.getApplicationContext();
        this.listener = listener;
        this.cameraHelper = new CameraHelper();
        this.cameraHelper.setStateCallback(stateCallback);
    }

    public static boolean isUvcVideoDevice(@Nullable UsbDevice device) {
        if (device == null) return false;
        if (device.getDeviceClass() == UsbConstants.USB_CLASS_VIDEO) return true;
        for (int i = 0; i < device.getInterfaceCount(); i++) {
            UsbInterface intf = device.getInterface(i);
            if (intf != null && intf.getInterfaceClass() == UsbConstants.USB_CLASS_VIDEO) {
                return true;
            }
        }
        return false;
    }

    private final ICameraHelper.StateCallback stateCallback = new ICameraHelper.StateCallback() {
        @Override
        public void onAttach(UsbDevice device) {
            if (!isUvcVideoDevice(device)) {
                return; // Ignore ESP32-C3 CDC or non-UVC devices on the same hub
            }
            listener.onLog("检测到 UVC 摄像头: " + (device.getProductName() != null ? device.getProductName() : device.getDeviceName()));
            if (activeDevice == null) {
                activeDevice = device;
                listener.onCameraStatusChanged(false, "等待用户授权 UVC 摄像头...");
                cameraHelper.selectDevice(device);
            }
        }

        @Override
        public void onDeviceOpen(UsbDevice device, boolean isFirstOpen) {
            if (!isUvcVideoDevice(device)) return;
            cameraHelper.openCamera();
        }

        @Override
        public void onCameraOpen(UsbDevice device) {
            if (!isUvcVideoDevice(device)) return;
            selectPreferredPreviewSize();
            if (previewSurface != null && previewSurface.isValid()) {
                cameraHelper.addSurface(previewSurface, false);
            }
            cameraHelper.startPreview();
            cameraReady = true;
            Size sz = cameraHelper.getPreviewSize();
            String res = sz != null ? (sz.width + "x" + sz.height) : "默认分辨率";
            listener.onCameraStatusChanged(true, "已就绪 (" + res + ")");
            listener.onLog("UVC 预览已启动: " + res);
        }

        @Override
        public void onCameraClose(UsbDevice device) {
            cameraReady = false;
            currentSize = null;
            if (previewSurface != null) {
                cameraHelper.removeSurface(previewSurface);
            }
            listener.onCameraStatusChanged(false, "摄像头预览已关闭");
        }

        @Override
        public void onDeviceClose(UsbDevice device) {
            cameraReady = false;
            currentSize = null;
            if (activeDevice != null && device != null && activeDevice.getDeviceId() == device.getDeviceId()) {
                activeDevice = null;
            }
        }

        @Override
        public void onDetach(UsbDevice device) {
            if (activeDevice != null && device != null && activeDevice.getDeviceId() == device.getDeviceId()) {
                activeDevice = null;
                cameraReady = false;
                listener.onCameraStatusChanged(false, "UVC 摄像头已拔出");
                listener.onLog("UVC 摄像头已断开");
            }
        }

        @Override
        public void onCancel(UsbDevice device) {
            if (activeDevice != null && device != null && activeDevice.getDeviceId() == device.getDeviceId()) {
                activeDevice = null;
                cameraReady = false;
                listener.onCameraStatusChanged(false, "UVC 权限被取消");
            }
        }
    };

    @Nullable
    private Size pickBestSize(@Nullable List<Size> sizes, boolean hd) {
        if (sizes == null || sizes.isEmpty()) return null;
        Size bestMjpeg = null;
        for (Size s : sizes) {
            if (s.type == UVC_VS_FRAME_MJPEG && (hd || s.width <= 1600)) {
                if (bestMjpeg == null || (s.width * s.height > bestMjpeg.width * bestMjpeg.height)) {
                    bestMjpeg = s;
                }
            }
        }
        if (bestMjpeg != null) return bestMjpeg;

        int fallbackMaxW = hd ? 1600 : 1280;
        Size bestFallback = null;
        for (Size s : sizes) {
            if (s.width <= fallbackMaxW) {
                if (bestFallback == null || (s.width * s.height > bestFallback.width * bestFallback.height)) {
                    bestFallback = s;
                }
            }
        }
        return bestFallback != null ? bestFallback : sizes.get(0);
    }

    private void selectPreferredPreviewSize() {
        try {
            Size best = pickBestSize(cameraHelper.getSupportedSizeList(), hdMode);
            if (best == null) return;
            cameraHelper.setPreviewSize(best);
            currentSize = best;
        } catch (Exception e) {
            listener.onLog("切换 UVC 分辨率失败，使用默认: " + e.getMessage());
        }
    }

    public synchronized boolean applyHdMode(boolean hd) {
        this.hdMode = hd;
        if (!cameraReady) return false;
        try {
            Size target = pickBestSize(cameraHelper.getSupportedSizeList(), hd);
            if (target == null) return false;
            if (currentSize != null && currentSize.width == target.width &&
                currentSize.height == target.height && currentSize.type == target.type) {
                return false;
            }
            cameraHelper.stopPreview();
            cameraHelper.setPreviewSize(target);
            currentSize = target;
            cameraHelper.startPreview();
            String res = target.width + "x" + target.height;
            listener.onCameraStatusChanged(true, "已就绪 (" + res + ")");
            listener.onLog("已切换 UVC 分辨率 (" + (hd ? "HD" : "标准") + "): " + res);
            return true;
        } catch (Exception e) {
            listener.onLog("切换 UVC 分辨率失败: " + e.getMessage());
            return false;
        }
    }

    public void scanExistingDevices() {
        if (cameraReady) return;
        activeDevice = null;
        UsbManager usbManager = (UsbManager) context.getSystemService(Context.USB_SERVICE);
        if (usbManager == null) return;
        for (UsbDevice dev : usbManager.getDeviceList().values()) {
            if (isUvcVideoDevice(dev)) {
                activeDevice = dev;
                listener.onCameraStatusChanged(false, "正在连接已插入的 UVC 摄像头...");
                cameraHelper.selectDevice(dev);
                break;
            }
        }
    }

    public void bindSurface(@NonNull Surface surface) {
        this.previewSurface = surface;
        if (cameraReady && surface.isValid()) {
            cameraHelper.addSurface(surface, false);
        }
    }

    public void unbindSurface(@NonNull Surface surface) {
        if (this.previewSurface == surface) {
            this.previewSurface = null;
        }
        try {
            cameraHelper.removeSurface(surface);
        } catch (Exception ignored) {
        }
    }

    public boolean isReady() {
        return cameraReady;
    }

    public void captureJpeg(@NonNull File tempFile, @NonNull CaptureCallback callback) {
        if (!cameraReady) {
            callback.onFailure("UVC Cam Not Ready");
            return;
        }
        if (!captureInFlight.compareAndSet(false, true)) {
            callback.onFailure("UVC Capture Busy");
            return;
        }
        try {
            ImageCapture.OutputFileOptions options = new ImageCapture.OutputFileOptions.Builder(tempFile).build();
            cameraHelper.takePicture(options, new ImageCapture.OnImageCaptureCallback() {
                @Override
                public void onImageSaved(@NonNull ImageCapture.OutputFileResults outputFileResults) {
                    byte[] bytes = null;
                    String readErr = null;
                    try {
                        bytes = readAllBytes(tempFile);
                    } catch (IOException e) {
                        readErr = "Read JPEG Err";
                    } finally {
                        //noinspection ResultOfMethodCallIgnored
                        tempFile.delete();
                        captureInFlight.set(false);
                    }
                    if (bytes != null) {
                        callback.onSuccess(bytes);
                    } else {
                        callback.onFailure(readErr != null ? readErr : "Read JPEG Err");
                    }
                }

                @Override
                public void onError(int imageCaptureError, @NonNull String message, @Nullable Throwable cause) {
                    //noinspection ResultOfMethodCallIgnored
                    tempFile.delete();
                    captureInFlight.set(false);
                    callback.onFailure("UVC Cap Err: " + message);
                }
            });
        } catch (Exception e) {
            //noinspection ResultOfMethodCallIgnored
            tempFile.delete();
            captureInFlight.set(false);
            callback.onFailure("UVC Cap Err: " + e.getMessage());
        }
    }

    private static byte[] readAllBytes(File file) throws IOException {
        try (FileInputStream fis = new FileInputStream(file);
             ByteArrayOutputStream bos = new ByteArrayOutputStream()) {
            byte[] buf = new byte[8192];
            int n;
            while ((n = fis.read(buf)) != -1) {
                bos.write(buf, 0, n);
            }
            return bos.toByteArray();
        }
    }

    public void release() {
        cameraReady = false;
        activeDevice = null;
        try {
            cameraHelper.release();
        } catch (Exception ignored) {
        }
    }
}
