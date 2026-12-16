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

    private final Context context;
    private final StatusListener listener;
    private final ICameraHelper cameraHelper;

    private Surface previewSurface;
    private UsbDevice activeDevice;
    private volatile boolean cameraReady = false;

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
            if (previewSurface != null) {
                cameraHelper.removeSurface(previewSurface);
            }
            listener.onCameraStatusChanged(false, "摄像头预览已关闭");
        }

        @Override
        public void onDeviceClose(UsbDevice device) {
            cameraReady = false;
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

    private void selectPreferredPreviewSize() {
        try {
            List<Size> sizes = cameraHelper.getSupportedSizeList();
            if (sizes == null || sizes.isEmpty()) return;
            Size best = null;
            for (Size s : sizes) {
                if (s.width <= 1600) {
                    if (best == null || (s.width * s.height > best.width * best.height)) {
                        best = s;
                    }
                }
            }
            if (best == null) best = sizes.get(0);
            cameraHelper.setPreviewSize(best);
        } catch (Exception e) {
            listener.onLog("切换 UVC 分辨率失败，使用默认: " + e.getMessage());
        }
    }

    public void scanExistingDevices() {
        if (cameraReady || activeDevice != null) return;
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
        ImageCapture.OutputFileOptions options = new ImageCapture.OutputFileOptions.Builder(tempFile).build();
        cameraHelper.takePicture(options, new ImageCapture.OnImageCaptureCallback() {
            @Override
            public void onImageSaved(@NonNull ImageCapture.OutputFileResults outputFileResults) {
                try {
                    byte[] bytes = readAllBytes(tempFile);
                    callback.onSuccess(bytes);
                } catch (IOException e) {
                    callback.onFailure("Read JPEG Err");
                } finally {
                    //noinspection ResultOfMethodCallIgnored
                    tempFile.delete();
                }
            }

            @Override
            public void onError(int imageCaptureError, @NonNull String message, @Nullable Throwable cause) {
                //noinspection ResultOfMethodCallIgnored
                tempFile.delete();
                callback.onFailure("UVC Cap Err: " + message);
            }
        });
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
