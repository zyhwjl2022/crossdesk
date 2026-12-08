package cn.zyhwjl.crossdeskhost;

import android.content.Context;
import android.content.SharedPreferences;

import org.json.JSONArray;
import org.json.JSONObject;

import java.util.ArrayList;
import java.util.List;

/** Incoming controller history for the host, newest first. */
final class HostRecords {
    static final int MAX_RECORDS = 20;
    private static final String PREFS = "host-records";
    private static final String KEY_RECORDS = "records";

    static final class Record {
        String controllerId;
        String publicKey;
        String name;
        long lastConnectedAt;
        boolean trusted;
    }

    private final SharedPreferences preferences;

    HostRecords(Context context) {
        preferences = context.getSharedPreferences(PREFS, Context.MODE_PRIVATE);
    }

    List<Record> list() {
        List<Record> result = new ArrayList<>();
        try {
            JSONArray array = new JSONArray(preferences.getString(KEY_RECORDS, "[]"));
            for (int i = 0; i < array.length(); i++) {
                JSONObject item = array.getJSONObject(i);
                Record record = new Record();
                record.controllerId = item.optString("controller_id", "");
                record.publicKey = item.optString("public_key", "");
                record.name = item.optString("name", "");
                record.lastConnectedAt = item.optLong("last_connected_at", 0);
                record.trusted = item.optBoolean("trusted", false);
                if (!record.controllerId.isEmpty()) result.add(record);
            }
        } catch (Exception ignored) { }
        return result;
    }

    synchronized void record(String controllerId, List<HostTrust.Device> trustedDevices,
                             String deviceId, String name) {
        if (controllerId == null || controllerId.isEmpty()) return;
        if (controllerId.startsWith("C-")) controllerId = controllerId.substring(2);
        List<Record> records = list();
        Record existing = null;
        for (Record record : records) {
            if (record.controllerId.equals(controllerId)) {
                existing = record;
                break;
            }
        }
        if (existing == null) {
            existing = new Record();
            existing.controllerId = controllerId;
        }
        records.remove(existing);
        existing.lastConnectedAt = System.currentTimeMillis();
        existing.name = name == null ? "" : name;
        if (deviceId != null && !deviceId.isEmpty()) existing.controllerId = deviceId;
        existing.trusted = false;
        if (trustedDevices != null) {
            for (HostTrust.Device device : trustedDevices) {
                if (device.deviceId.equals(existing.controllerId)) {
                    existing.trusted = true;
                    existing.publicKey = device.publicKey;
                    break;
                }
            }
        }
        records.add(0, existing);
        while (records.size() > MAX_RECORDS) records.remove(records.size() - 1);
        save(records);
    }

    synchronized void clear() {
        preferences.edit().remove(KEY_RECORDS).apply();
    }

    void remove(String controllerId) {
        List<Record> records = list();
        records.removeIf(record -> record.controllerId.equals(controllerId));
        save(records);
    }

    private void save(List<Record> records) {
        JSONArray array = new JSONArray();
        for (Record record : records) {
            try {
                array.put(new JSONObject().put("controller_id", record.controllerId)
                        .put("public_key", record.publicKey).put("name", record.name)
                        .put("last_connected_at", record.lastConnectedAt)
                        .put("trusted", record.trusted));
            } catch (Exception ignored) { }
        }
        preferences.edit().putString(KEY_RECORDS, array.toString()).apply();
    }
}