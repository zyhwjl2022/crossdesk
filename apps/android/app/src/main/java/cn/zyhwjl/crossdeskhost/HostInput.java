package cn.zyhwjl.crossdeskhost;

import java.io.BufferedReader;
import java.io.BufferedWriter;
import java.io.InputStreamReader;
import java.io.OutputStreamWriter;
import java.nio.charset.StandardCharsets;

/**
 * Persistent root injector. The daemon runs through app_process so it inherits
 * the shell/root uid that may call InputManager.injectInputEvent; the app itself
 * cannot hold INJECT_EVENTS.
 */
final class HostInput {
    private Process process;
    private BufferedWriter writer;
    private Thread reader;
    private volatile boolean ready;

    synchronized boolean start(android.content.Context context, int screenWidth, int screenHeight) {
        if (ready) return true;
        stop();
        try {
            String classpath = context.getPackageCodePath();
            String command = "CLASSPATH=" + classpath
                    + " app_process /system/bin cn.zyhwjl.crossdeskhost.HostInputDaemon";
            process = Runtime.getRuntime().exec(new String[]{"su", "-c", command});
            writer = new BufferedWriter(new OutputStreamWriter(
                    process.getOutputStream(), StandardCharsets.UTF_8));
            BufferedReader stdout = new BufferedReader(new InputStreamReader(
                    process.getInputStream(), StandardCharsets.UTF_8));
            BufferedReader stderr = new BufferedReader(new InputStreamReader(
                    process.getErrorStream(), StandardCharsets.UTF_8));
            final Object lock = new Object();
            final boolean[] reported = {false};
            reader = new Thread(() -> {
                try {
                    String line;
                    while ((line = stdout.readLine()) != null) {
                        if ("READY".equals(line)) {
                            synchronized (lock) {
                                ready = true;
                                reported[0] = true;
                                lock.notifyAll();
                            }
                        }
                    }
                } catch (Exception ignored) { }
                synchronized (lock) {
                    ready = false;
                    lock.notifyAll();
                }
            }, "host-input-out");
            reader.setDaemon(true);
            reader.start();
            Thread errors = new Thread(() -> {
                try {
                    String line;
                    while ((line = stderr.readLine()) != null) {
                        android.util.Log.w("CrossDeskHost", "injector: " + line);
                    }
                } catch (Exception ignored) { }
            }, "host-input-err");
            errors.setDaemon(true);
            errors.start();
            synchronized (lock) {
                long deadline = System.currentTimeMillis() + 8000;
                while (!ready && System.currentTimeMillis() < deadline) {
                    lock.wait(Math.max(1, deadline - System.currentTimeMillis()));
                }
            }
            if (ready) {
                writer.write("{\"screen\":{\"w\":" + screenWidth + ",\"h\":" + screenHeight + "}}");
                writer.newLine();
                writer.flush();
            }
            return ready;
        } catch (Exception error) {
            android.util.Log.w("CrossDeskHost", "injector start failed", error);
            stop();
            return false;
        }
    }

    synchronized void inject(String json) {
        if (!ready || writer == null) return;
        try {
            writer.write(json);
            writer.newLine();
            writer.flush();
        } catch (Exception error) {
            ready = false;
        }
    }

    synchronized void stop() {
        ready = false;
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
    }
}
