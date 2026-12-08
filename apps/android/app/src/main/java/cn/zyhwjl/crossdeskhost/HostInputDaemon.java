package cn.zyhwjl.crossdeskhost;

/**
 * Root-side input injector entry: one JSON RemoteAction per stdin line. Kept for
 * deployments that only need injection; the host now uses RootHostDaemon.
 */
public final class HostInputDaemon {
    public static void main(String[] args) {
        try {
            android.os.Looper.prepareMainLooper();
            HostInjector injector = new HostInjector();
            System.out.println("READY");
            System.out.flush();
            injector.monitorInput(System.in);
            android.os.Looper.loop();
        } catch (Throwable error) {
            System.out.println("FATAL " + error);
            System.out.flush();
        }
    }
}
