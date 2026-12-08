package cn.zyhwjl.crossdeskhost;

import java.io.BufferedInputStream;
import java.io.BufferedReader;
import java.io.BufferedWriter;
import java.io.DataInputStream;
import java.io.IOException;
import java.io.InputStreamReader;
import java.io.OutputStreamWriter;
import java.nio.ByteBuffer;
import java.nio.charset.StandardCharsets;
import java.util.concurrent.LinkedBlockingQueue;

/**
 * Root helper process started through app_process (RootHostDaemon). It injects
 * remote input and mirrors the display with root privileges, which the app
 * process cannot do on its own: INJECT_EVENTS and CAPTURE_VIDEO_OUTPUT are
 * signature permissions and MediaProjection stops at the lock screen.
 */
final class HostRoot {
    interface FrameSink {
        void onRootFrame(ByteBuffer bgra, int width, int height, int rowStride,
                         long timestampUs, String identity);
        void onPanelSize(int width, int height, int density);
    }

    private static final int MAX_FRAME_BYTES = 1920 * 1920 * 4;

    private Process process;
    private BufferedWriter writer;
    private Thread reader;
    private Thread errors;
    private Thread io;
    private volatile boolean ready;
    private volatile long frames;
    private volatile int targetFps = 30;
    private final LinkedBlockingQueue<String> outbound = new LinkedBlockingQueue<>();
    private FrameSink sink;
    private volatile String identity = "";

    synchronized boolean start(android.content.Context context, FrameSink frameSink) {
        if (ready) return true;
        stop();
        sink = frameSink;
        try {
            String command = "CLASSPATH=" + context.getPackageCodePath()
                    + " app_process /system/bin cn.zyhwjl.crossdeskhost.RootHostDaemon";
            process = Runtime.getRuntime().exec(new String[]{"su", "-c", command});
            writer = new BufferedWriter(new OutputStreamWriter(
                    process.getOutputStream(), StandardCharsets.UTF_8));
            errors = new Thread(() -> {
                try (BufferedReader stderr = new BufferedReader(new InputStreamReader(
                        process.getErrorStream(), StandardCharsets.UTF_8))) {
                    String line;
                    while ((line = stderr.readLine()) != null) {
                        android.util.Log.w("CrossDeskHostRoot", line);
                    }
                } catch (Exception ignored) { }
            }, "crossdesk-root-err");
            errors.setDaemon(true);
            errors.start();
            final Object lock = new Object();
            reader = new Thread(() -> readLoop(new DataInputStream(
                    new BufferedInputStream(process.getInputStream(), 1 << 20)), lock),
                    "crossdesk-root-out");
            reader.setDaemon(true);
            reader.start();
            synchronized (lock) {
                long deadline = System.currentTimeMillis() + 10000;
                while (!ready && System.currentTimeMillis() < deadline) {
                    lock.wait(Math.max(1, deadline - System.currentTimeMillis()));
                }
            }
            if (!ready) {
                stop();
                return false;
            }
            io = new Thread(this::ioLoop, "crossdesk-root-in");
            io.setDaemon(true);
            io.start();
            return true;
        } catch (Exception error) {
            android.util.Log.w("CrossDeskHost", "root helper failed", error);
            stop();
            return false;
        }
    }

    boolean ready() {
        return ready;
    }

    long frameCount() {
        return frames;
    }

    void setIdentity(String value) {
        identity = value == null ? "" : value;
    }

    /** Injects one RemoteAction JSON document. */
    void inject(String json) {
        if (!ready || json == null) return;
        enqueue(json);
    }

    /** Preview rate; the pump keeps up to 30 fps and the encoder drops the rest. */
    void setTargetFps(int fps) {
        targetFps = Math.max(1, Math.min(30, fps));
        enqueue("capture on " + targetFps);
    }

    private void enqueue(String line) {
        // Pointer deltas are coalesced by the injector; bound the queue anyway.
        if (outbound.size() > 256) outbound.poll();
        outbound.offer(line);
    }

    private void ioLoop() {
        try {
            while (true) {
                String line = outbound.take();
                BufferedWriter current = writer;
                if (current == null) return;
                current.write(line);
                current.newLine();
                current.flush();
            }
        } catch (InterruptedException ignored) {
        } catch (Exception error) {
            ready = false;
        }
    }

    private void readLoop(DataInputStream stdout, Object lock) {
        try {
            while (true) {
                String line = readAsciiLine(stdout);
                if (line == null) break;
                if (line.equals("READY")) {
                    synchronized (lock) {
                        ready = true;
                        lock.notifyAll();
                    }
                    continue;
                }
                if (line.startsWith("FATAL")) {
                    android.util.Log.w("CrossDeskHostRoot", line);
                    synchronized (lock) {
                        ready = false;
                        lock.notifyAll();
                    }
                    continue;
                }
                if (line.startsWith("D ")) {
                    String[] parts = line.split(" ");
                    if (parts.length == 4) {
                        try {
                            int panelWidth = Integer.parseInt(parts[1]);
                            int panelHeight = Integer.parseInt(parts[2]);
                            int density = Integer.parseInt(parts[3]);
                            FrameSink target = sink;
                            if (target != null) target.onPanelSize(panelWidth, panelHeight, density);
                        } catch (NumberFormatException ignored) { }
                    }
                    continue;
                }
                if (!line.startsWith("F ")) continue;
                String[] parts = line.split(" ");
                if (parts.length != 5) continue;
                try {
                    int w = Integer.parseInt(parts[1]);
                    int h = Integer.parseInt(parts[2]);
                    int stride = Integer.parseInt(parts[3]);
                    int length = Integer.parseInt(parts[4]);
                    if (w <= 0 || h <= 0 || stride < w * 4 || length != stride * h ||
                            length > MAX_FRAME_BYTES) continue;
                    byte[] bytes = new byte[length];
                    stdout.readFully(bytes);
                    java.nio.ByteBuffer direct = java.nio.ByteBuffer.allocateDirect(length);
                    direct.put(bytes);
                    direct.flip();
                    ++frames;
                    if (frames % 30 == 1) {
                        android.util.Log.i("CrossDeskHost", "root frame " + w + "x" + h
                                + " #" + frames);
                    }
                    FrameSink target = sink;
                    if (target != null) {
                        target.onRootFrame(direct, w, h, stride,
                                android.os.SystemClock.elapsedRealtimeNanos() / 1000,
                                identity);
                    }
                } catch (NumberFormatException | IOException ignored) { }
            }
        } catch (Exception ignored) {
        } finally {
            synchronized (lock) {
                ready = false;
                lock.notifyAll();
            }
        }
    }

    private static String readAsciiLine(DataInputStream in) throws IOException {
        StringBuilder text = new StringBuilder(32);
        while (true) {
            int value = in.read();
            if (value < 0) return text.length() == 0 ? null : text.toString();
            if (value == '\n') return text.toString();
            if (value != '\r') text.append((char) value);
            if (text.length() > 128) return null;
        }
    }

    synchronized void stop() {
        ready = false;
        // app_process is exec'd from su/sh; destroy() only reaps the first child,
        // so ask the helper to exit and then kill the remaining tree.
        try {
            if (writer != null) {
                writer.flush();
            }
        } catch (Exception ignored) { }
        try {
            new ProcessBuilder("su", "-c",
                    "for p in $(pgrep -f cn.zyhwjl.crossdeskhost.RootHostDaemon); do kill -9 $p; done")
                    .start().waitFor();
        } catch (Exception ignored) { }
        if (io != null) {
            io.interrupt();
            io = null;
        }
        outbound.clear();
        if (writer != null) {
            try { writer.close(); } catch (Exception ignored) { }
            writer = null;
        }
        if (process != null) {
            process.destroy();
            process = null;
        }
        if (reader != null) {
            reader.interrupt();
            reader = null;
        }
        if (errors != null) {
            errors.interrupt();
            errors = null;
        }
    }
}