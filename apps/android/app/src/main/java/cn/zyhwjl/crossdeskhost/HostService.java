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
import android.media.projection.MediaProjection;
import android.media.projection.MediaProjectionManager;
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
        HostCapture.Callback {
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
    private HostInput input;
    private HostCapture capture;
    private String host;
    private int port;
    private String scope;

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
        if (Build.VERSION.SDK_INT >= 29) {
            startForeground(NOTIFICATION_ID, notification("被控端已启用"),
                    ServiceInfo.FOREGROUND_SERVICE_TYPE_SPECIAL_USE);
        } else {
            startForeground(NOTIFICATION_ID, notification("被控端已启用"));
        }
        active = true;
        status = "正在登录服务器";
        if (ACTION_PROJECTION.equals(action) && intent != null) {
            Intent data = intent.getParcelableExtra(EXTRA_RESULT_DATA);
            int resultCode = intent.getIntExtra(EXTRA_RESULT_CODE, 0);
            startProjection(resultCode, data);
        } else {
            ensurePeer();
            ensureInput();
        }
        return START_STICKY;
    }

    private void ensurePeer() {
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
            status = "等待控制端连接";
        } catch (Exception error) {
            status = "被控初始化失败";
            Log.w("CrossDeskHost", "peer init failed", error);
        }
    }

    private synchronized void ensureInput() {
        if (input != null) return;
        input = new HostInput();
        worker.execute(() -> {
            android.util.DisplayMetrics metrics = getResources().getDisplayMetrics();
            if (!input.start(this, metrics.widthPixels, metrics.heightPixels)) {
                Log.w("CrossDeskHost", "input injector unavailable");
            }
        });
    }

    private void startProjection(int resultCode, Intent data) {
        if (data == null) {
            status = "未获得屏幕录制授权";
            return;
        }
        if (Build.VERSION.SDK_INT >= 29) {
            startForeground(NOTIFICATION_ID, notification("正在采集屏幕"),
                    ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PROJECTION);
        }
        MediaProjectionManager manager =
                (MediaProjectionManager) getSystemService(Context.MEDIA_PROJECTION_SERVICE);
        MediaProjection projection = manager.getMediaProjection(resultCode, data);
        if (projection == null) {
            status = "屏幕录制授权无效";
            return;
        }
        if (peer == null) ensurePeer();
        capture = new HostCapture(this, peer, this);
        if (!capture.start(projection)) {
            status = "屏幕采集启动失败";
            capture = null;
            return;
        }
        status = "屏幕采集中";
    }

    @Override
    public void onIdentity(String value) {
        identity = value;
        status = "已登录，等待控制端";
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
        if (isConnected) ensureInput();
    }

    @Override
    public void onInput(String actionJson) {
        if (input != null) input.inject(actionJson);
    }

    @Override
    public void onCaptureFrameRate(int fps) {
        if (capture != null) capture.setTargetFps(fps);
    }

    @Override
    public void onDisplayConfigured(int width, int height, int density) { }

    @Override
    public void onCaptureSize(int width, int height, int density) { }

    @Override
    public void onCaptureStopped(String reason) {
        status = "屏幕采集已停止";
    }

    @Override
    public void onDestroy() {
        active = false;
        connected = false;
        status = "已停止";
        if (capture != null) capture.stop();
        if (peer != null) {
            peer.stop();
            peer.destroy();
            peer = null;
        }
        if (input != null) {
            input.stop();
            input = null;
        }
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
