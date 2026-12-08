package cn.zyhwjl.crossdeskhost;

import java.nio.ByteBuffer;

/** Native controlled-side peer. All callbacks arrive on native threads. */
final class HostPeer {
    interface Listener {
        void onIdentity(String identity);
        void onConnection(boolean connected, String remote);
        void onInput(String actionJson);
        void onCaptureFrameRate(int fps);
        void onDisplayConfigured(int width, int height, int density);
        void onControllerTrusted(String json);
        void onControllerRejected(String json);
    }

    /** Implemented by HostService: owns the trusted-device list and records. */
    interface TrustListener {
        boolean hostTrustRequired();
        boolean hostIsTrusted(String publicKey);
        boolean hostIsTrustedDeviceId(String deviceId);
    }

    private final Listener listener;
    private long handle;

    HostPeer(Listener listener) {
        this.listener = listener;
    }

    boolean create(String host, int port, String identity, String logDirectory,
                   String certificateBundle, String appVersion, String deviceName,
                   String trustSeed, int width, int height, int density) {
        if (handle != 0) return true;
        handle = nCreate(this, host, port, identity == null ? "" : identity,
                logDirectory, certificateBundle, appVersion, deviceName,
                trustSeed == null ? "" : trustSeed, width, height, density);
        return handle != 0;
    }

    boolean start() {
        return handle != 0 && nStart(handle) == 0;
    }

    void stop() {
        if (handle != 0) nStop(handle);
    }

    void destroy() {
        if (handle == 0) return;
        long current = handle;
        handle = 0;
        nDestroy(current);
    }

    boolean pushFrame(ByteBuffer frame, int width, int height, int rowStride,
                      long timestampUs) {
        return handle != 0 && nPushFrame(handle, frame, width, height, rowStride,
                timestampUs);
    }

    void applyPanelSize(int width, int height, int density) {
        if (handle != 0) nApplyPanelSize(handle, width, height, density);
    }

    void configureDisplay(int width, int height, int density) {
        if (handle != 0) nConfigureDisplay(handle, width, height, density);
    }

    void requestKeyFrame() {
        if (handle != 0) nRequestKeyFrame(handle);
    }

    void setTrustPolicy(boolean required) {
        if (handle != 0) nSetTrustPolicy(handle, required);
    }

    boolean handleTrustMessage(String json) {
        return handle != 0 && nHandleTrustMessage(handle, json);
    }

    void tick() {
        if (handle != 0) nTick(handle);
    }

    int frameRate() {
        return handle == 0 ? 30 : nFrameRate(handle);
    }

    boolean connected() {
        return handle != 0 && nConnected(handle);
    }

    String deviceId() {
        return handle == 0 ? "" : nDeviceId(handle);
    }

    /** Native platform callbacks for the trusted-controller policy. */
    @SuppressWarnings("unused")
    boolean hostTrustRequired() {
        return listener instanceof TrustListener && ((TrustListener) listener).hostTrustRequired();
    }

    @SuppressWarnings("unused")
    boolean hostIsTrusted(String publicKey) {
        return listener instanceof TrustListener && ((TrustListener) listener).hostIsTrusted(publicKey);
    }

    @SuppressWarnings("unused")
    boolean hostIsTrustedDeviceId(String deviceId) {
        return listener instanceof TrustListener &&
                ((TrustListener) listener).hostIsTrustedDeviceId(deviceId);
    }

    /** Called from the native platform when a controller proof must be checked. */
    @SuppressWarnings("unused")
    boolean hostVerifyProof(String proofJson, String nonce, String publicKey,
                            String name, String deviceId) {
        return nVerifyProof(proofJson, nonce, publicKey, name, deviceId);
    }

    /** Native platform callback: the helper cannot reach the server, so relay. */
    @SuppressWarnings("unused")
    private void hostTrustMessage(String json) {
        if (handle != 0 && json != null) nHandleTrustMessage(handle, json);
    }

    @SuppressWarnings("unused")
    private void onHostEvent(int type, String data) {
        switch (type) {
            case 1: listener.onIdentity(data); break;
            case 2: {
                boolean connected = false;
                String remote = "";
                try {
                    org.json.JSONObject value = new org.json.JSONObject(data);
                    connected = value.optBoolean("connected", false);
                    remote = value.optString("remote", "");
                } catch (Exception ignored) { }
                listener.onConnection(connected, remote);
                break;
            }
            case 3: listener.onInput(data); break;
            case 4: {
                try {
                    listener.onCaptureFrameRate(Integer.parseInt(data));
                } catch (NumberFormatException ignored) { }
                break;
            }
            case 6: listener.onControllerTrusted(data); break;
            case 7: listener.onControllerRejected(data); break;
            case 5: {
                try {
                    org.json.JSONObject value = new org.json.JSONObject(data);
                    listener.onDisplayConfigured(value.optInt("width", 0),
                            value.optInt("height", 0), value.optInt("density", 0));
                } catch (Exception ignored) { }
                break;
            }
            default: break;
        }
    }

    private static native long nCreate(HostPeer owner, String host, int port,
            String identity, String logDirectory, String certificateBundle,
            String appVersion, String deviceName, String trustSeed, int width,
            int height, int density);
    private static native int nStart(long handle);
    private static native void nStop(long handle);
    private static native void nDestroy(long handle);
    private static native boolean nPushFrame(long handle, ByteBuffer frame,
            int width, int height, int rowStride, long timestampUs);
    private static native void nApplyPanelSize(long handle, int width, int height, int density);
    private static native void nConfigureDisplay(long handle, int width,
            int height, int density);
    private static native void nRequestKeyFrame(long handle);
    private static native String nDeviceId(long handle);
    private static native void nSetTrustPolicy(long handle, boolean required);
    private static native boolean nHandleTrustMessage(long handle, String json);
    private static native void nTick(long handle);
    private static native int nFrameRate(long handle);
    private static native boolean nConnected(long handle);
    static native boolean nVerifyProof(String proofJson, String nonce,
            String publicKey, String name, String deviceId);

    static {
        System.loadLibrary("crossdesk_android");
    }
}
