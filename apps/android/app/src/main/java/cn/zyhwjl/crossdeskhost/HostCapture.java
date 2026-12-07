package cn.zyhwjl.crossdeskhost;

import android.content.Context;
import android.graphics.PixelFormat;
import android.graphics.Point;
import android.hardware.display.DisplayManager;
import android.hardware.display.VirtualDisplay;
import android.media.Image;
import android.media.ImageReader;
import android.media.projection.MediaProjection;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.SystemClock;
import android.util.DisplayMetrics;
import android.view.Display;
import android.view.WindowManager;

import java.nio.ByteBuffer;

/** MediaProjection mirror capture feeding BGRA frames to the native host. */
final class HostCapture extends MediaProjection.Callback
        implements DisplayManager.DisplayListener {
    interface Callback {
        void onCaptureSize(int width, int height, int density);
        void onCaptureStopped(String reason);
    }

    private final Context context;
    private final HostPeer peer;
    private final Callback callback;
    private final DisplayManager displayManager;
    private final HandlerThread thread;
    private final Handler handler;

    private MediaProjection projection;
    private VirtualDisplay display;
    private ImageReader reader;
    private int width;
    private int height;
    private int density;
    private int rotation = -1;
    private int displayId = Display.DEFAULT_DISPLAY;
    private volatile int targetFps = 30;
    private long lastFrameMs;
    private boolean running;

    HostCapture(Context context, HostPeer peer, Callback callback) {
        this.context = context.getApplicationContext();
        this.peer = peer;
        this.callback = callback;
        this.displayManager = (DisplayManager) context.getSystemService(Context.DISPLAY_SERVICE);
        this.thread = new HandlerThread("crossdesk-host-capture");
        this.thread.start();
        this.handler = new Handler(thread.getLooper());
    }

    boolean start(MediaProjection mediaProjection) {
        if (running) return true;
        projection = mediaProjection;
        projection.registerCallback(this, handler);
        displayManager.registerDisplayListener(this, handler);
        if (!createCapture()) {
            stop();
            return false;
        }
        running = true;
        return true;
    }

    void setTargetFps(int fps) {
        targetFps = Math.max(1, Math.min(60, fps));
    }

    private boolean createCapture() {
        releaseCapture();
        Display displayInfo = displayManager.getDisplay(displayId);
        if (displayInfo == null) return false;
        rotation = displayInfo.getRotation();
        Point size = new Point();
        displayInfo.getRealSize(size);
        width = size.x & ~1;
        height = size.y & ~1;
        if (rotation == 1 || rotation == 3) {
            int swap = width;
            width = height;
            height = swap;
        }
        DisplayMetrics metrics = new DisplayMetrics();
        displayInfo.getRealMetrics(metrics);
        density = Math.max(1, metrics.densityDpi);
        reader = ImageReader.newInstance(width, height, PixelFormat.RGBA_8888, 3);
        reader.setOnImageAvailableListener(this::onImageAvailable, handler);
        int flags = DisplayManager.VIRTUAL_DISPLAY_FLAG_AUTO_MIRROR;
        display = projection.createVirtualDisplay("CrossDeskHost", width, height,
                density, flags, reader.getSurface(), null, handler);
        if (display == null) {
            releaseCapture();
            return false;
        }
        peer.configureDisplay(width, height, density);
        peer.requestKeyFrame();
        callback.onCaptureSize(width, height, density);
        return true;
    }

    private void onImageAvailable(ImageReader source) {
        Image image = null;
        try {
            image = source.acquireLatestImage();
            if (image == null) return;
            long now = SystemClock.elapsedRealtime();
            int interval = Math.max(1, 1000 / Math.max(1, targetFps));
            if (now - lastFrameMs < interval) return;
            lastFrameMs = now;
            Image.Plane plane = image.getPlanes()[0];
            ByteBuffer buffer = plane.getBuffer();
            int rowStride = plane.getRowStride();
            peer.pushFrame(buffer, width, height, rowStride,
                    SystemClock.elapsedRealtimeNanos() / 1000);
        } catch (Exception ignored) {
        } finally {
            if (image != null) image.close();
        }
    }

    private void releaseCapture() {
        if (display != null) {
            display.release();
            display = null;
        }
        if (reader != null) {
            reader.close();
            reader = null;
        }
    }

    void stop() {
        running = false;
        displayManager.unregisterDisplayListener(this);
        releaseCapture();
        if (projection != null) {
            try { projection.unregisterCallback(this); } catch (Exception ignored) { }
            projection.stop();
            projection = null;
        }
        thread.quitSafely();
    }

    @Override
    public void onStop() {
        if (running) {
            running = false;
            releaseCapture();
            callback.onCaptureStopped("projection stopped");
        }
    }

    @Override
    public void onDisplayAdded(int id) { }

    @Override
    public void onDisplayRemoved(int id) { }

    @Override
    public void onDisplayChanged(int id) {
        // Android 14+ allows only one VirtualDisplay per MediaProjection token,
        // so rotation cannot recreate the mirror. Keep the original geometry
        // for now; a later root-scoped capture can rebuild without the token.
        if (id == displayId && running) {
            // Geometry stays at the size negotiated when capture started.
        }
    }
}
