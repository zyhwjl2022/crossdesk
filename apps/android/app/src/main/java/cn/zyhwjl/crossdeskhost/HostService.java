package cn.zyhwjl.crossdeskhost;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.ServiceInfo;
import android.os.Build;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;
import android.util.Base64;
import android.util.Log;

import java.io.File;
import java.io.FileOutputStream;
import java.nio.charset.StandardCharsets;
import java.security.KeyStore;
import java.security.cert.X509Certificate;
import java.security.KeyStore;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import javax.net.ssl.TrustManager;
import javax.net.ssl.TrustManagerFactory;
import javax.net.ssl.X509TrustManager;

/** Foreground service that keeps this phone reachable as a CrossDesk host. */
public final class HostService extends Service implements HostPeer.Listener,
        HostPeer.TrustListener {
    static final String ACTION_START = "cn.zyhwjl.crossdeskhost.HOST_START";
    static final String ACTION_STOP = "cn.zyhwjl.crossdeskhost.HOST_STOP";
    static final String ACTION_PROJECTION = "cn.zyhwjl.crossdeskhost.HOST_PROJECTION";
    static final String EXTRA_RESULT_CODE = "result_code";
    static final String EXTRA_RESULT_DATA = "result_data";

    static volatile String identity = "";
    static volatile String status = "未启动";
    static volatile boolean active = false;
    static volatile boolean connected = false;

    private static final String CHANNEL = "crossdesk-host";
    private static final int NOTIFICATION_ID = 0x0C0D;
    private final ExecutorService worker = Executors.newSingleThreadExecutor();
    private final Handler main = new Handler(Looper.getMainLooper());
    private HostPeer peer;
    private volatile HostRoot root;
    private volatile boolean rootStarting;
    private volatile long lastRootFrameAt;
    private final Handler watchdog = new Handler(Looper.getMainLooper());
    private final Runnable watchdogTick = new Runnable() {
        @Override public void run() {
            try {
                // Recreate the helper only when it died or stopped producing frames
                // after it had already delivered some. A brand-new connection has
                // no frames yet, so that case must not trigger a restart.
                // Never restart capture because the screen is static: SurfaceFlinger
                // only produces frames on change, so "no new frame" is normal and
                // restarting here tears down the peer a controller is waiting on.
                // Only a helper that exited needs replacement.
                final boolean helperDown = root == null || !root.ready();
                if (helperDown) {
                    Log.w("CrossDeskHost", "root helper down, restarting");
                    ensureRoot(true);
                }
            } catch (Exception ignored) { }
            watchdog.postDelayed(this, 10000);
        }
    };

    private void startWatchdog() {
        watchdog.removeCallbacks(watchdogTick);
        watchdog.postDelayed(watchdogTick, 10000);
    }
    private String host;
    private int port;
    private String scope;
    static volatile HostService instance;
    private HostTrust trust;
    private HostRecords records;
    private final Handler trustTicker = new Handler(Looper.getMainLooper());
    private final Runnable trustTick = new Runnable() {
        @Override public void run() {
            HostPeer current = peer;
            if (current != null) current.tick();
            trustTicker.postDelayed(this, 1000);
        }
    };

    static void start(Context context) {
        Intent intent = new Intent(context, HostService.class).setAction(ACTION_START);
        if (Build.VERSION.SDK_INT >= 26) context.startForegroundService(intent);
        else context.startService(intent);
    }

    static void stop(Context context) {
        context.startService(new Intent(context, HostService.class).setAction(ACTION_STOP));
    }

    @Override
    public void onCreate() {
        super.onCreate();
        instance = this;
        createChannel();
    }

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
        String action = intent == null ? ACTION_START : intent.getAction();
        if (ACTION_STOP.equals(action)) {
            stopSelf();
            return START_NOT_STICKY;
        }
        SharedPreferences preferences = getSharedPreferences("settings", MODE_PRIVATE);
        host = preferences.getString("host", "api.crossdesk.cn");
        port = preferences.getInt("port", 9099);
        scope = "host:" + host + ":" + port;
        if (trust == null) trust = new HostTrust(this);
        if (records == null) records = new HostRecords(this);
        if (Build.VERSION.SDK_INT >= 29) {
            startForeground(NOTIFICATION_ID, notification("被控端已启用"),
                    ServiceInfo.FOREGROUND_SERVICE_TYPE_SPECIAL_USE);
        } else {
            startForeground(NOTIFICATION_ID, notification("被控端已启用"));
        }
        active = true;
        status = "正在登录服务器";
        ensurePeer();
        ensureRoot(false);
        startWatchdog();
        return START_STICKY;
    }

    // onStartCommand can arrive twice in quick succession (boot receiver and the
    // Magisk watchdog). Without this lock both calls create a peer, the second
    // one replaces the field and the controller stays attached to the orphan.
    private synchronized void ensurePeer() {
        Log.i("CrossDeskHost", "ensurePeer pid=" + android.os.Process.myPid() +
                " existing=" + (peer != null));
        if (peer != null) return;
        try {
            File logs = new File(getNoBackupFilesDir(), "host-logs");
            if (!logs.isDirectory() && !logs.mkdirs())
                throw new IllegalStateException("log directory unavailable");
            String stored = "";
            try {
                stored = new SecretStore(this).get(scope);
                // Older builds stored a controller-only id without a password;
                // it cannot authenticate a host, so register a device-key identity.
                if (stored != null && !stored.contains("@")) stored = "";
            } catch (Exception error) {
                Log.w("CrossDeskHost", "identity read failed", error);
            }
            String version = "0.0.0";
            try {
                version = getPackageManager().getPackageInfo(getPackageName(), 0).versionName;
            } catch (Exception ignored) { }
            String trustSeed;
            try {
                trustSeed = NativeSession.trustKey(this);
            } catch (Exception error) {
                status = "设备身份不可用";
                Log.w("CrossDeskHost", "trust identity unavailable", error);
                return;
            }
            HostPeer created = new HostPeer(this);
            boolean initialized = created.create(host, port, stored, logs.getAbsolutePath(),
                    exportTrust().getAbsolutePath(), version, "CrossDesk Android",
                    trustSeed, 1080, 2400, 480);
            if (!initialized || !created.start()) {
                status = "无法登录服务器";
                created.destroy();
                return;
            }
            peer = created;
            Log.i("CrossDeskHost", "peer created id=" + created.deviceId());
            created.setTrustPolicy(trust.required());
            status = "等待控制端连接";
            trustTicker.removeCallbacks(trustTick);
            trustTicker.postDelayed(trustTick, 1000);
        } catch (Exception error) {
            status = "被控初始化失败";
            Log.w("CrossDeskHost", "peer init failed", error);
        }
    }

    /**
     * Root helper: input injection plus mirror capture. The app process cannot
     * hold INJECT_EVENTS/CAPTURE_VIDEO_OUTPUT, and MediaProjection would stop
     * at the lock screen, so capture lives in the su-launched helper instead.
     */
    private synchronized void ensureRoot(final boolean forceRestart) {
        if (rootStarting) return;
        if (!forceRestart && root != null && root.ready()) return;
        rootStarting = true;
        final HostRoot previous = forceRestart ? root : null;
        if (forceRestart) root = null;
        worker.execute(() -> {
            try {
                if (previous != null) {
                    previous.stop();
                    killOrphanHelpers();
                }
            HostRoot created = new HostRoot();
            boolean started = created.start(this, new HostRoot.FrameSink() {
                @Override
                public void onRootFrame(java.nio.ByteBuffer bgra, int width, int height,
                                        int rowStride, long timestampUs, String ignored) {
                    HostPeer current = peer;
                    if (current == null) {
                        android.util.Log.w("CrossDeskHost", "root frame without peer");
                        return;
                    }
                    boolean pushed = current.pushFrame(bgra, width, height, rowStride, timestampUs);
                    if (!pushed) {
                        android.util.Log.w("CrossDeskHost", "root frame push rejected");
                    }
                    lastRootFrameAt = System.currentTimeMillis();
                }

                @Override
                public void onPanelSize(int width, int height, int density) {
                    HostPeer current = peer;
                    if (current != null) current.applyPanelSize(width, height, density);
                }
            });
            if (!started) {
                status = "root 采集不可用，请确认已授予 su";
                Log.w("CrossDeskHost", "root helper unavailable");
                return;
            }
            root = created;
            HostPeer current = peer;
            if (current != null) {
                root.setIdentity(current.deviceId());
                if (current.connected()) root.setTargetFps(current.frameRate());
            }
            status = "屏幕采集中";
            lastRootFrameAt = System.currentTimeMillis();
            } finally {
                rootStarting = false;
            }
        });
    }

    /** The helper forks su/sh/app_process; stop() only reaps the direct child. */
    private static void killOrphanHelpers() {
        try {
            final java.io.File self = new java.io.File("/proc/self");
            for (java.io.File entry : self.listFiles()) {
                final String pid = entry.getName();
                if (!pid.matches("[0-9]+")) continue;
                final java.io.File cmdline = new java.io.File(entry, "cmdline");
                final byte[] bytes = readFile(cmdline);
                if (bytes == null) continue;
                final String text = new String(bytes, java.nio.charset.StandardCharsets.UTF_8);
                if (text.contains("RootHostDaemon")) {
                    android.os.Process.killProcess(Integer.parseInt(pid));
                }
            }
        } catch (Exception ignored) { }
    }

    private static byte[] readFile(java.io.File file) {
        try (java.io.FileInputStream in = new java.io.FileInputStream(file)) {
            java.io.ByteArrayOutputStream out = new java.io.ByteArrayOutputStream();
            byte[] buffer = new byte[512];
            int read;
            while ((read = in.read(buffer)) > 0) out.write(buffer, 0, read);
            return out.toByteArray();
        } catch (Exception error) {
            return null;
        }
    }

    private void startProjection(int resultCode, Intent data) {
        // Kept for compatibility with launchers that still request projection;
        // the host now captures through the root helper instead.
        ensureRoot(false);
    }

    @Override
    public void onIdentity(String value) {
        identity = value;
        status = "已登录，等待控制端";
        if (root != null) root.setIdentity(value);
        if (value == null || !value.contains("@")) return;
        final String saved = value;
        worker.execute(() -> {
            try {
                new SecretStore(this).put(scope, saved);
            } catch (Exception error) {
                Log.w("CrossDeskHost", "identity save failed", error);
            }
        });
    }

    @Override
    public void onConnection(boolean isConnected, String remote) {
        connected = isConnected;
        active = true;
        status = isConnected ? "控制端已连接" : "等待控制端连接";
        if (isConnected && records != null) {
            records.record(remote, trust == null ? null : trust.list(), "", "");
        }
        lastRootFrameAt = System.currentTimeMillis();
        if (root == null) ensureRoot(false);
    }

    @Override
    public void onInput(String actionJson) {
        if (root != null && root.ready()) root.inject(actionJson);
        else ensureRoot(false);
    }

    @Override
    public void onCaptureFrameRate(int fps) {
        if (root != null) root.setTargetFps(fps);
    }

    @Override
    public void onDisplayConfigured(int width, int height, int density) { }

    @Override
    public boolean hostTrustRequired() {
        return trust != null && trust.required();
    }

    @Override
    public boolean hostIsTrusted(String publicKey) {
        return trust != null && trust.contains(publicKey);
    }

    @Override
    public boolean hostIsTrustedDeviceId(String deviceId) {
        return trust != null && trust.containsDeviceId(deviceId);
    }

    @Override
    public void onControllerTrusted(String json) {
        try {
            org.json.JSONObject value = new org.json.JSONObject(json);
            String name = value.optString("name", "");
            String deviceId = value.optString("device_id", "");
            if (records != null) {
                records.record(deviceId, trust == null ? null : trust.list(), deviceId, name);
            }
            if (peer != null) peer.requestKeyFrame();
            connected = true;
        } catch (Exception ignored) { }
    }

    @Override
    public void onControllerRejected(String json) {
        Log.w("CrossDeskHost", "controller rejected: " + json);
    }

    /** Applies a new trusted-device policy to the running peer. */
    static void refreshTrustPolicy() {
        HostService current = instance;
        if (current != null && current.peer != null && current.trust != null)
            current.peer.setTrustPolicy(current.trust.required());
    }

    static HostTrust trustedDevices(Context context) {
        return new HostTrust(context.getApplicationContext());
    }

    static HostRecords records(Context context) {
        return new HostRecords(context.getApplicationContext());
    }

    @Override
    public void onDestroy() {
        trustTicker.removeCallbacks(trustTick);
        active = false;
        connected = false;
        status = "已停止";
        if (root != null) {
            root.stop();
            root = null;
        }
        if (peer != null) {
            peer.stop();
            peer.destroy();
            peer = null;
        }
        watchdog.removeCallbacks(watchdogTick);
        if (instance == this) instance = null;
        worker.shutdownNow();
        super.onDestroy();
    }

    @Override
    public IBinder onBind(Intent intent) {
        return null;
    }

    private File exportTrust() throws Exception {
        File file = new File(getNoBackupFilesDir(), "host-ca.pem");
        if (file.isFile() && file.length() > 0) return file;
        TrustManagerFactory factory = TrustManagerFactory.getInstance(
                TrustManagerFactory.getDefaultAlgorithm());
        factory.init((KeyStore) null);
        StringBuilder pem = new StringBuilder();
        for (TrustManager manager : factory.getTrustManagers()) {
            if (manager instanceof X509TrustManager) {
                for (X509Certificate certificate :
                        ((X509TrustManager) manager).getAcceptedIssuers()) {
                    pem.append("-----BEGIN CERTIFICATE-----\n")
                            .append(Base64.encodeToString(certificate.getEncoded(), Base64.NO_WRAP))
                            .append("\n-----END CERTIFICATE-----\n");
                }
            }
        }
        try (FileOutputStream out = new FileOutputStream(file)) {
            out.write(pem.toString().getBytes(StandardCharsets.UTF_8));
        }
        return file;
    }

    private void createChannel() {
        NotificationManager manager =
                (NotificationManager) getSystemService(Context.NOTIFICATION_SERVICE);
        NotificationChannel channel = new NotificationChannel(CHANNEL, "CrossDesk 被控端",
                NotificationManager.IMPORTANCE_LOW);
        manager.createNotificationChannel(channel);
    }

    private Notification notification(String text) {
        Intent open = new Intent(this, HostActivity.class);
        PendingIntent pending = PendingIntent.getActivity(this, 0, open,
                PendingIntent.FLAG_UPDATE_CURRENT | PendingIntent.FLAG_IMMUTABLE);
        return new Notification.Builder(this, CHANNEL)
                .setContentTitle("CrossDesk")
                .setContentText(text)
                .setSmallIcon(android.R.drawable.stat_sys_upload)
                .setContentIntent(pending)
                .setOngoing(true)
                .build();
    }
}
