package cn.zyhwjl.crossdeskhost;

import android.content.Context;
import android.graphics.PixelFormat;
import android.hardware.display.DisplayManager;
import android.hardware.display.VirtualDisplay;
import android.media.Image;
import android.media.ImageReader;
import android.os.Build;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.Looper;
import android.os.SystemClock;
import android.util.Base64;
import android.util.DisplayMetrics;
import android.view.Display;
import android.view.Surface;

import java.io.BufferedOutputStream;
import java.io.BufferedReader;
import java.io.DataOutputStream;
import java.io.FileDescriptor;
import java.io.FileOutputStream;
import java.io.InputStreamReader;
import java.lang.reflect.Method;
import java.nio.ByteBuffer;
import java.nio.charset.StandardCharsets;

/**
 * Root helper: injects remote input and mirrors the display through the hidden
 * DisplayManager API. Runs from app_process under su, so it holds
 * CAPTURE_VIDEO_OUTPUT and INJECT_EVENTS; no MediaProjection consent and no
 * keyguard capture restriction apply.
 *
 * stdin: one JSON per line. RemoteAction JSON is injected; "capture on|off [fps]"
 * toggles the frame pump.
 * stdout: "READY", "FATAL ...", and "F <w> <h> <stride> <base64 BGRA>".
 * stderr: injector diagnostics only, which the app reads on a separate thread.
 */
public final class RootHostDaemon {
    private static final int MAX_LONG_EDGE = 1920;
    private static final int MAX_FRAME_RATE = 30;

    private final HostInjector injector;
    private final DisplayManager manager;
    private final HandlerThread captureThread;
    private final Handler captureHandler;
    private VirtualDisplay display;
    private ImageReader reader;
    private volatile int targetFps = MAX_FRAME_RATE;
    private volatile boolean streaming = true;
    private long lastFrameMs;
    private static volatile DataOutputStream framesOut;
    private DataOutputStream frameOut;
    private int width;
    private int height;
    private int rotation = -1;
    private long frames;
    private final int[] panel = new int[3];

    private RootHostDaemon() throws Exception {
        injector = new HostInjector();
        manager = systemDisplayManager();
        captureThread = new HandlerThread("crossdesk-root-display");
        captureThread.start();
        captureHandler = new Handler(captureThread.getLooper());
    }

    public static void main(String[] args) {
        try {
            Looper.prepareMainLooper();
            RootHostDaemon daemon = new RootHostDaemon();
            if (daemon.manager == null) {
                fatal("display manager unavailable");
                return;
            }
            daemon.startCapture();
            daemon.frameOut = new DataOutputStream(new BufferedOutputStream(
                    new FileOutputStream(FileDescriptor.out), 1 << 20));
            framesOut = daemon.frameOut;
            if (daemon.panel[0] > 0) {
                daemon.frameOut.writeBytes("D " + daemon.panel[0] + " " +
                        daemon.panel[1] + " " + daemon.panel[2] + "\n");
            }
            daemon.frameOut.writeBytes("READY\n");
            daemon.frameOut.flush();
            daemon.loop();
        } catch (Throwable error) {
            fatal(String.valueOf(error));
        }
    }

    private static void fatal(String reason) {
        try {
            DataOutputStream out = framesOut;
            if (out != null) {
                out.writeBytes("FATAL " + reason + "\n");
                out.flush();
            } else {
                System.err.println("FATAL " + reason);
                System.err.flush();
            }
        } catch (Throwable ignored) { }
    }

    private void loop() throws Exception {
        BufferedReader in = new BufferedReader(
                new InputStreamReader(System.in, StandardCharsets.UTF_8));
        String line;
        while ((line = in.readLine()) != null) {
            try {
                if (line.startsWith("capture ")) {
                    configureCapture(line);
                } else if (line.contains("\"device_trust_")) {
                    // Handled by the peer before it reaches the helper; ignore
                    // so an older app build cannot inject them as input.
                    continue;
                } else {
                    injector.inject(line);
                }
            } catch (Exception error) {
                System.err.println("ERR " + error);
                System.err.flush();
            }
        }
        stopCapture();
    }

    private void configureCapture(String line) {
        String[] parts = line.trim().split("\\s+");
        streaming = parts.length < 2 || !"off".equals(parts[1]);
        if (parts.length >= 3) {
            try {
                targetFps = Math.max(1, Math.min(MAX_FRAME_RATE, Integer.parseInt(parts[2])));
            } catch (NumberFormatException ignored) { }
        }
    }

    /**
     * Hidden ActivityThread API gives an app_process program a system Context;
     * the compile-time SDK hides it, so reflection keeps the build clean.
     */
    private static DisplayManager systemDisplayManager() {
        try {
            Class<?> activityThreadClass = Class.forName("android.app.ActivityThread");
            Object activityThread = activityThreadClass.getMethod("systemMain").invoke(null);
            Context context = (Context) activityThreadClass.getMethod("getSystemContext")
                    .invoke(activityThread);
            if (context != null) {
                return (DisplayManager) context.getSystemService(Context.DISPLAY_SERVICE);
            }
        } catch (Throwable ignored) { }
        return null;
    }

    private synchronized void startCapture() {
        if (display != null) return;
        try {
            Display source = manager.getDisplay(Display.DEFAULT_DISPLAY);
            if (source == null) return;
            rotation = source.getRotation();
            android.graphics.Point size = new android.graphics.Point();
            source.getRealSize(size);
            DisplayMetrics metrics = new DisplayMetrics();
            source.getRealMetrics(metrics);
            boolean landscape = rotation == 1 || rotation == 3;
            int logicalWidth = landscape ? size.y : size.x;
            int logicalHeight = landscape ? size.x : size.y;
            int longest = Math.max(logicalWidth, logicalHeight);
            if (longest > MAX_LONG_EDGE) {
                double ratio = (double) MAX_LONG_EDGE / longest;
                logicalWidth = (int) Math.round(logicalWidth * ratio);
                logicalHeight = (int) Math.round(logicalHeight * ratio);
            }
            width = logicalWidth & ~1;
            height = logicalHeight & ~1;
            int surfaceWidth = landscape ? height : width;
            int surfaceHeight = landscape ? width : height;
            reader = ImageReader.newInstance(surfaceWidth, surfaceHeight,
                    PixelFormat.RGBA_8888, 3);
            // Report the physical panel as the host display: the mirror surface
            // is a scaled stand-in and the aspect is taken from the panel.
            panel[0] = size.x;
            panel[1] = size.y;
            panel[2] = metrics.densityDpi;
            // Injection coordinates are normalised, so the injector has to know the
            // panel size before it can turn one into a pixel. Without this it fell
            // back to its 1080x2400 placeholder and every touch landed short: on a
            // 1440x3200 panel only the first 75% of the screen was reachable.
            // Send the dimensions in the current rotation, because that is the
            // space the injected MotionEvent lives in.
            int injectWidth = landscape ? size.y : size.x;
            int injectHeight = landscape ? size.x : size.y;
            injector.inject("{\"screen\":{\"w\":" + injectWidth + ",\"h\":" + injectHeight + "}}");
            display = createMirrorDisplay(surfaceWidth, surfaceHeight, reader.getSurface());
            if (display == null) {
                fatal("mirror display rejected");
                release(reader, null);
                reader = null;
                return;
            }
            final ImageReader pumpReader = reader;
            Thread pump = new Thread(() -> pumpImages(pumpReader), "crossdesk-frame-pump");
            pump.setDaemon(true);
            pump.start();
        } catch (Throwable error) {
            fatal("capture " + error);
        }
    }

    private VirtualDisplay createMirrorDisplay(int w, int h, Surface surface) throws Exception {
        // Hidden static API used by scrcpy: createVirtualDisplay(name, width, height,
        // displayIdToMirror, surface). Secure flags are unavailable below Android
        // 12, but mirrored content is captured through CAPTURE_VIDEO_OUTPUT.
        Method mirror = DisplayManager.class.getMethod("createVirtualDisplay",
                String.class, int.class, int.class, int.class, Surface.class);
        return (VirtualDisplay) mirror.invoke(null, "CrossDeskHost", w, h,
                Display.DEFAULT_DISPLAY, surface);
    }

    private void pumpImages(ImageReader source) {
        while (display != null) {
            try {
                Image image = source.acquireNextImage();
                if (image == null) continue;
                onImage(image);
            } catch (Throwable error) {
                return;
            }
        }
    }

    private void onImage(Image image) {
        try {
            if (!streaming) return;
            long now = SystemClock.elapsedRealtime();
            int interval = Math.max(1, 1000 / Math.max(1, targetFps));
            if (now - lastFrameMs < interval) return;
            lastFrameMs = now;
            Image.Plane plane = image.getPlanes()[0];
            ByteBuffer buffer = plane.getBuffer();
            int stride = plane.getRowStride();
            int w = image.getWidth();
            int h = image.getHeight();
            final int rowBytes = w * 4;
            final int required = stride * (h - 1) + rowBytes;
            if (buffer.remaining() < required) return;
            byte[] bytes = new byte[stride * h];
            buffer.position(0);
            buffer.get(bytes, 0, required);
            if (required < bytes.length) {
                // The last row is not padded to stride; duplicate it for libyuv.
                System.arraycopy(bytes, required - rowBytes, bytes, required,
                        bytes.length - required);
            }
            DataOutputStream sink = frameOut;
            if (sink == null) return;
            sink.writeBytes("F " + w + " " + h + " " + stride + " " + bytes.length + "\n");
            sink.write(bytes);
            sink.flush();
            ++frames;
        } catch (Throwable ignored) {
            // A released reader or a transient buffer error must not kill the daemon.
        } finally {
            image.close();
        }
    }

    private static void release(ImageReader reader, VirtualDisplay display) {
        if (display != null) {
            try { display.release(); } catch (Throwable ignored) { }
        }
        if (reader != null) {
            try { reader.close(); } catch (Throwable ignored) { }
        }
    }

    private synchronized void stopCapture() {
        release(reader, display);
        reader = null;
        display = null;
        captureThread.quitSafely();
    }
}
