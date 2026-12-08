package cn.zyhwjl.crossdeskhost;

import android.content.Context;
import android.content.SharedPreferences;
import android.util.Base64;

import org.json.JSONArray;
import org.json.JSONObject;

import java.nio.charset.StandardCharsets;
import java.security.KeyFactory;
import java.security.PublicKey;
import java.security.Signature;
import java.security.spec.X509EncodedKeySpec;
import java.util.ArrayList;
import java.util.Iterator;
import java.util.List;

/**
 * Trusted controller list for the host, mirroring the desktop behaviour:
 * the controller proves its device key over the control stream (transcript
 * "crossdesk.device-trust.v1", nonce, key, controller id, name) and is only
 * admitted when that key is in this list while the restriction is on.
 */
final class HostTrust {
    static final int MAX_DEVICES = 128;
    private static final String PREFS = "host-trust";
    private static final String KEY_ENABLED = "enabled";
    private static final String KEY_DEVICES = "devices";

    static final class Device {
        final String publicKey;
        final String name;
        final String deviceId;

        Device(String publicKey, String name, String deviceId) {
            this.publicKey = publicKey;
            this.name = name == null ? "" : name;
            this.deviceId = deviceId == null ? "" : deviceId;
        }
    }

    private final SharedPreferences preferences;

    HostTrust(Context context) {
        preferences = context.getSharedPreferences(PREFS, Context.MODE_PRIVATE);
    }

    boolean required() {
        return preferences.getBoolean(KEY_ENABLED, false);
    }

    void setRequired(boolean value) {
        preferences.edit().putBoolean(KEY_ENABLED, value).apply();
    }

    List<Device> list() {
        List<Device> result = new ArrayList<>();
        try {
            JSONArray array = new JSONArray(preferences.getString(KEY_DEVICES, "[]"));
            for (int i = 0; i < array.length(); i++) {
                JSONObject item = array.getJSONObject(i);
                String key = item.optString("public_key", "");
                if (isHex(key, 32)) {
                    result.add(new Device(key, item.optString("name", ""),
                            item.optString("device_id", "")));
                }
            }
        } catch (Exception ignored) { }
        return result;
    }

    boolean contains(String publicKey) {
        if (publicKey == null) return false;
        for (Device device : list()) if (device.publicKey.equals(publicKey)) return true;
        return false;
    }

    boolean containsDeviceId(String deviceId) {
        if (deviceId == null || deviceId.isEmpty()) return false;
        for (Device device : list()) if (device.deviceId.equals(deviceId)) return true;
        return false;
    }

    /** Adds or replaces by public key; returns false when full or invalid. */
    boolean add(Device device) {
        if (device == null || !isHex(device.publicKey, 32)) return false;
        List<Device> devices = list();
        for (int i = 0; i < devices.size(); i++) {
            if (devices.get(i).publicKey.equals(device.publicKey)) {
                devices.set(i, device);
                return save(devices);
            }
        }
        if (devices.size() >= MAX_DEVICES) return false;
        devices.add(device);
        return save(devices);
    }

    boolean remove(String publicKey) {
        List<Device> devices = list();
        boolean removed = false;
        for (Iterator<Device> it = devices.iterator(); it.hasNext(); ) {
            if (it.next().publicKey.equals(publicKey)) {
                it.remove();
                removed = true;
            }
        }
        return removed && save(devices);
    }

    private boolean save(List<Device> devices) {
        JSONArray array = new JSONArray();
        try {
            for (Device device : devices) {
                array.put(new JSONObject().put("public_key", device.publicKey)
                        .put("name", device.name).put("device_id", device.deviceId));
            }
        } catch (Exception error) {
            return false;
        }
        return preferences.edit().putString(KEY_DEVICES, array.toString()).commit();
    }

    /** Parses the desktop/controller "crossdesk-pairing" document. */
    static Device parsePairing(String text) {
        if (text == null) return null;
        String trimmed = text.trim();
        if (trimmed.isEmpty() || trimmed.length() > 2048) return null;
        try {
            JSONObject info = new JSONObject(trimmed);
            if (!"crossdesk-pairing".equals(info.optString("type"))
                    || info.optInt("version") != 1) return null;
            String key = info.optString("public_key", "");
            if (!isHex(key, 32)) return null;
            return new Device(key, info.optString("name", ""),
                    info.optString("device_id", ""));
        } catch (Exception error) {
            return null;
        }
    }

    static String pairingInfo(String publicKey, String deviceId, String name) {
        try {
            return new JSONObject().put("type", "crossdesk-pairing").put("version", 1)
                    .put("public_key", publicKey).put("device_id", deviceId)
                    .put("name", name).toString();
        } catch (Exception error) {
            return "";
        }
    }

    /** Verifies the controller's device_trust_proof against its Ed25519 key. */
    static boolean verifyProof(String proofJson, String nonce, String publicKey,
                               String name, String deviceId) {
        try {
            if (!isHex(publicKey, 32)) return false;
            JSONObject proof = new JSONObject(proofJson);
            if (proof.optInt("version") != 1) return false;
            if (!nonce.equals(proof.optString("nonce"))) return false;
            if (!publicKey.equals(proof.optString("public_key"))) return false;
            JSONArray transcript = new JSONArray()
                    .put("crossdesk.device-trust.v1").put(nonce).put(publicKey)
                    .put(deviceId).put(name);
            byte[] signature = hex(proof.optString("signature"));
            if (signature == null || signature.length != 64) return false;
            Signature verifier = Signature.getInstance("Ed25519");
            verifier.initVerify(ed25519Key(publicKey));
            verifier.update(transcript.toString().getBytes(StandardCharsets.UTF_8));
            return verifier.verify(signature);
        } catch (Exception error) {
            return false;
        }
    }

    static String fingerprint(String publicKey) {
        try {
            byte[] raw = hex(publicKey);
            if (raw == null) return "";
            byte[] digest = java.security.MessageDigest.getInstance("SHA-256").digest(raw);
            StringBuilder text = new StringBuilder();
            for (byte value : digest) text.append(String.format("%02x", value));
            return text.toString();
        } catch (Exception error) {
            return "";
        }
    }

    private static PublicKey ed25519Key(String publicKeyHex) throws Exception {
        byte[] raw = hex(publicKeyHex);
        if (raw == null) throw new IllegalArgumentException("key");
        // X.509 SubjectPublicKeyInfo prefix for Ed25519.
        byte[] prefix = {0x30, 0x2a, 0x30, 0x05, 0x06, 0x03, 0x2b, 0x65, 0x70, 0x03, 0x21, 0x00};
        byte[] encoded = new byte[prefix.length + raw.length];
        System.arraycopy(prefix, 0, encoded, 0, prefix.length);
        System.arraycopy(raw, 0, encoded, prefix.length, raw.length);
        return KeyFactory.getInstance("Ed25519").generatePublic(new X509EncodedKeySpec(encoded));
    }

    private static boolean isHex(String value, int bytes) {
        if (value == null || value.length() != bytes * 2) return false;
        for (int i = 0; i < value.length(); i++) {
            char c = value.charAt(i);
            if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
        }
        return true;
    }

    private static byte[] hex(String value) {
        if (value == null || value.length() % 2 != 0) return null;
        byte[] result = new byte[value.length() / 2];
        for (int i = 0; i < result.length; i++) {
            int high = Character.digit(value.charAt(i * 2), 16);
            int low = Character.digit(value.charAt(i * 2 + 1), 16);
            if (high < 0 || low < 0) return null;
            result[i] = (byte) ((high << 4) | low);
        }
        return result;
    }
}