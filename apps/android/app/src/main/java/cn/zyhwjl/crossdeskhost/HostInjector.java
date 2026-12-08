package cn.zyhwjl.crossdeskhost;

import android.os.SystemClock;
import android.view.InputDevice;
import android.view.InputEvent;
import android.view.KeyEvent;
import android.view.MotionEvent;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.BufferedReader;
import java.io.InputStreamReader;
import java.lang.reflect.Method;
import java.nio.charset.StandardCharsets;

/** Input injection through the hidden InputManagerGlobal, shared by the root helpers. */
final class HostInjector {
    private final Object manager;
    private final Method inject;
    private long gestureDownTime;
    private boolean touching;
    private int activePointers;
    private int metaState;
    private int screenWidth = 1080;
    private int screenHeight = 2400;

    HostInjector() throws Exception {
        Class<?> clazz = Class.forName("android.hardware.input.InputManagerGlobal");
        manager = clazz.getMethod("getInstance").invoke(null);
        inject = clazz.getMethod("injectInputEvent", InputEvent.class, int.class);
    }

    /**
     * The root input monitor forwards device-trust messages: the reader cannot
     * reach the server and the controller only sends them over this channel.
     */
    interface TrustRelay {
        void onTrustMessage(String json);
    }

    private TrustRelay relay;

    void setTrustRelay(TrustRelay value) {
        relay = value;
    }

    void inject(String line) throws Exception {
        dispatch(new JSONObject(line));
    }

    /** Background reader so injection never waits for a line from the app. */
    void monitorInput(final java.io.InputStream in) {
        Thread thread = new Thread(() -> {
            try (BufferedReader reader = new BufferedReader(
                    new InputStreamReader(in, StandardCharsets.UTF_8))) {
                String line;
                while ((line = reader.readLine()) != null) {
                    try {
                        JSONObject value = new JSONObject(line);
                        if (value.has("device_trust_challenge") || value.has("device_trust_proof")) {
                            if (relay != null) relay.onTrustMessage(line);
                            continue;
                        }
                        dispatch(value);
                    } catch (Exception error) {
                        System.out.println("ERR " + error);
                        System.out.flush();
                    }
                }
            } catch (Exception ignored) {
            }
        }, "crossdesk-injector-input");
        thread.setDaemon(true);
        thread.start();
    }

    private void dispatch(JSONObject action) throws Exception {
        JSONObject screen = action.optJSONObject("screen");
        if (screen != null) {
            screenWidth = Math.max(1, screen.optInt("w", screenWidth));
            screenHeight = Math.max(1, screen.optInt("h", screenHeight));
            android.util.Log.i("CrossDeskHostInput",
                    "injection panel " + screenWidth + "x" + screenHeight);
            return;
        }
        int type = action.optInt("type", -1);
        switch (type) {
            case 0: mouse(action.optJSONObject("mouse")); break;
            case 1: keyboard(action.optJSONObject("keyboard")); break;
            case 7: keyboardState(action.optJSONObject("keyboard_state")); break;
            case 13: text(action.optString("text", "")); break;
            case 17: touch(action.optJSONArray("contacts")); break;
            default: break;
        }
    }

    private void send(InputEvent event) {
        try {
            inject.invoke(manager, event, 0);
        } catch (Exception ignored) {
        } finally {
            if (event instanceof MotionEvent) ((MotionEvent) event).recycle();
        }
    }

    private void mouse(JSONObject mouse) {
        if (mouse == null) return;
        float x = (float) mouse.optDouble("x", 0);
        float y = (float) mouse.optDouble("y", 0);
        int flag = mouse.optInt("flag", 0);
        long now = SystemClock.uptimeMillis();
        switch (flag) {
            case 0: // move
                if (touching) sendMotion(MotionEvent.ACTION_MOVE, x, y, now);
                break;
            case 1: // left down
            case 3: // right down
            case 5: // middle down
                gestureDownTime = now;
                touching = true;
                sendMotion(MotionEvent.ACTION_DOWN, x, y, now);
                break;
            case 2: // left up
            case 4: // right up
            case 6: // middle up
                if (touching) sendMotion(MotionEvent.ACTION_UP, x, y, now);
                touching = false;
                break;
            default:
                break;
        }
    }

    private void sendMotion(int action, float x, float y, long now) {
        MotionEvent event = MotionEvent.obtain(gestureDownTime == 0 ? now : gestureDownTime,
                now, action, x, y, 0);
        event.setSource(InputDevice.SOURCE_TOUCHSCREEN);
        send(event);
    }

    private void touch(JSONArray contacts) {
        if (contacts == null || contacts.length() == 0) return;
        try {
            int count = contacts.length();
            MotionEvent.PointerProperties[] properties = new MotionEvent.PointerProperties[count];
            MotionEvent.PointerCoords[] coords = new MotionEvent.PointerCoords[count];
            int action = MotionEvent.ACTION_MOVE;
            int actionIndex = 0;
            boolean anyDown = false;
            boolean anyUp = false;
            int resolution = 1;
            int width = screenWidth;
            int height = screenHeight;
            for (int i = 0; i < count; i++) {
                JSONArray item = contacts.getJSONArray(i);
                int id = item.getInt(0);
                int phase = item.getInt(1);
                float nx = (float) item.getDouble(2);
                float ny = (float) item.getDouble(3);
                MotionEvent.PointerProperties property = new MotionEvent.PointerProperties();
                property.id = id;
                property.toolType = MotionEvent.TOOL_TYPE_FINGER;
                properties[i] = property;
                MotionEvent.PointerCoords coord = new MotionEvent.PointerCoords();
                coord.x = Math.max(0, Math.min(width - 1, nx * (width - 1)));
                coord.y = Math.max(0, Math.min(height - 1, ny * (height - 1)));
                coord.pressure = 1f;
                coord.size = 1f;
                coords[i] = coord;
                if (phase == 0) { anyDown = true; actionIndex = i; }
                if (phase == 2 || phase == 3) { anyUp = true; actionIndex = i; }
            }
            long now = SystemClock.uptimeMillis();
            if (anyDown) {
                action = activePointers == 0 ? MotionEvent.ACTION_DOWN
                        : MotionEvent.ACTION_POINTER_DOWN | (actionIndex << MotionEvent.ACTION_POINTER_INDEX_SHIFT);
                activePointers++;
            } else if (anyUp) {
                action = activePointers <= 1 ? MotionEvent.ACTION_UP
                        : MotionEvent.ACTION_POINTER_UP | (actionIndex << MotionEvent.ACTION_POINTER_INDEX_SHIFT);
                activePointers = Math.max(0, activePointers - 1);
            } else if (activePointers == 0) {
                return;
            }
            if (gestureDownTime == 0) gestureDownTime = now;
            MotionEvent event = MotionEvent.obtain(gestureDownTime, now, action, count,
                    properties, coords, metaState, 0, 1f, 1f, 0, 0,
                    InputDevice.SOURCE_TOUCHSCREEN, 0);
            send(event);
            if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL) {
                gestureDownTime = 0;
                activePointers = 0;
            }
            return;
        } catch (Exception ignored) {
        }
    }

    private void keyboard(JSONObject key) {
        if (key == null) return;
        int vk = key.optInt("key_value", 0);
        boolean down = key.optInt("flag", 0) == 0;
        int code = androidKey(vk);
        if (code == 0) return;
        if (code == KeyEvent.KEYCODE_CTRL_LEFT || code == KeyEvent.KEYCODE_CTRL_RIGHT) {
            metaState = down ? (metaState | KeyEvent.META_CTRL_ON) : (metaState & ~KeyEvent.META_CTRL_ON);
        } else if (code == KeyEvent.KEYCODE_SHIFT_LEFT || code == KeyEvent.KEYCODE_SHIFT_RIGHT) {
            metaState = down ? (metaState | KeyEvent.META_SHIFT_ON) : (metaState & ~KeyEvent.META_SHIFT_ON);
        } else if (code == KeyEvent.KEYCODE_ALT_LEFT || code == KeyEvent.KEYCODE_ALT_RIGHT) {
            metaState = down ? (metaState | KeyEvent.META_ALT_ON) : (metaState & ~KeyEvent.META_ALT_ON);
        } else if (code == KeyEvent.KEYCODE_META_LEFT || code == KeyEvent.KEYCODE_META_RIGHT) {
            metaState = down ? (metaState | KeyEvent.META_META_ON) : (metaState & ~KeyEvent.META_META_ON);
        }
        long now = SystemClock.uptimeMillis();
        KeyEvent event = new KeyEvent(now, now,
                down ? KeyEvent.ACTION_DOWN : KeyEvent.ACTION_UP,
                code, 0, metaState);
        event.setSource(InputDevice.SOURCE_KEYBOARD);
        send(event);
    }

    private void keyboardState(JSONObject state) {
        if (state == null) return;
        JSONArray keys = state.optJSONArray("pressed_keys");
        metaState = 0;
        if (keys != null) {
            for (int i = 0; i < keys.length(); i++) {
                try {
                    int code = androidKey(keys.getJSONObject(i).optInt("key_value", 0));
                    if (code == KeyEvent.KEYCODE_CTRL_LEFT || code == KeyEvent.KEYCODE_CTRL_RIGHT) metaState |= KeyEvent.META_CTRL_ON;
                    else if (code == KeyEvent.KEYCODE_SHIFT_LEFT || code == KeyEvent.KEYCODE_SHIFT_RIGHT) metaState |= KeyEvent.META_SHIFT_ON;
                    else if (code == KeyEvent.KEYCODE_ALT_LEFT || code == KeyEvent.KEYCODE_ALT_RIGHT) metaState |= KeyEvent.META_ALT_ON;
                    else if (code == KeyEvent.KEYCODE_META_LEFT || code == KeyEvent.KEYCODE_META_RIGHT) metaState |= KeyEvent.META_META_ON;
                } catch (Exception ignored) { }
            }
        }
    }

    private void text(String value) {
        if (value == null || value.isEmpty()) return;
        String escaped = value.replace(" ", "%s")
                .replace("'", "\\'").replace("\"", "\\\"");
        try {
            Runtime.getRuntime().exec(new String[]{"input", "text", escaped}).waitFor();
        } catch (Exception ignored) { }
    }

    private static int androidKey(int vk) {
        if (vk >= 0x41 && vk <= 0x5A) return KeyEvent.KEYCODE_A + (vk - 0x41);
        if (vk >= 0x30 && vk <= 0x39) return KeyEvent.KEYCODE_0 + (vk - 0x30);
        if (vk >= 0x70 && vk <= 0x7B) return KeyEvent.KEYCODE_F1 + (vk - 0x70);
        switch (vk) {
            case 0x08: return KeyEvent.KEYCODE_DEL;
            case 0x09: return KeyEvent.KEYCODE_TAB;
            case 0x0D: return KeyEvent.KEYCODE_ENTER;
            case 0x1B: return KeyEvent.KEYCODE_ESCAPE;
            case 0x20: return KeyEvent.KEYCODE_SPACE;
            case 0x11: return KeyEvent.KEYCODE_CTRL_LEFT;
            case 0x10: return KeyEvent.KEYCODE_SHIFT_LEFT;
            case 0x12: return KeyEvent.KEYCODE_ALT_LEFT;
            case 0x5B: return KeyEvent.KEYCODE_META_LEFT;
            case 0x25: return KeyEvent.KEYCODE_DPAD_LEFT;
            case 0x26: return KeyEvent.KEYCODE_DPAD_UP;
            case 0x27: return KeyEvent.KEYCODE_DPAD_RIGHT;
            case 0x28: return KeyEvent.KEYCODE_DPAD_DOWN;
            case 0x24: return KeyEvent.KEYCODE_MOVE_HOME;
            case 0x23: return KeyEvent.KEYCODE_MOVE_END;
            case 0x21: return KeyEvent.KEYCODE_PAGE_UP;
            case 0x22: return KeyEvent.KEYCODE_PAGE_DOWN;
            case 0x2D: return KeyEvent.KEYCODE_INSERT;
            case 0x2E: return KeyEvent.KEYCODE_FORWARD_DEL;
            case 0xA6: return KeyEvent.KEYCODE_BACK;
            case 0xAC: return KeyEvent.KEYCODE_HOME;
            case 0x5D: return KeyEvent.KEYCODE_APP_SWITCH;
            case 0x5F: return KeyEvent.KEYCODE_POWER;
            default: return 0;
        }
    }
}
