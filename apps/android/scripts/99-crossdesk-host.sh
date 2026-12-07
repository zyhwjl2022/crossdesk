#!/system/bin/sh
# CrossDesk Android host boot/watchdog. Installed under /data/adb/service.d.
PKG=cn.zyhwjl.crossdeskhost
LOG=/data/adb/crossdesk-host.log
until [ "$(getprop sys.boot_completed)" = 1 ]; do sleep 2; done
sleep 3
appops set "$PKG" PROJECT_MEDIA allow >/dev/null 2>&1
svc power stayon true >/dev/null 2>&1
settings put system screen_off_timeout 2147483647 >/dev/null 2>&1
echo "$(date) boot watchdog start" >> "$LOG"
# Wake and dismiss a swipe-only keyguard; a secure lock still needs one manual unlock.
input keyevent 224 >/dev/null 2>&1
input swipe 720 2600 720 800 200 >/dev/null 2>&1
sleep 1

capture_active() { dumpsys media_projection 2>/dev/null | grep -q "$PKG"; }
permission_dialog() { dumpsys window 2>/dev/null | grep -q "MediaProjectionPermissionActivity"; }

allow_projection() {
  # Flyme/SystemUI still shows the consent sheet even with PROJECT_MEDIA=allow.
  # Coordinates are for the 1440x3200 panel; the dialog is centred above the nav bar.
  input tap 1014 2866 >/dev/null 2>&1
}

request_capture() {
  input keyevent 224 >/dev/null 2>&1
  am start -n "$PKG/.ProjectionRequestActivity" >/dev/null 2>&1
  sleep 2
  if permission_dialog; then
    echo "$(date) allowing projection" >> "$LOG"
    allow_projection
  fi
  sleep 2
}

while true; do
  if ! pidof "$PKG" >/dev/null 2>&1; then
    echo "$(date) process missing, restart" >> "$LOG"
    am start-foreground-service -n "$PKG/.HostService" -a "$PKG.HOST_START" >/dev/null 2>&1
    sleep 2
    request_capture
  elif ! capture_active; then
    if permission_dialog; then
      allow_projection
    else
      echo "$(date) capture missing, request projection" >> "$LOG"
      request_capture
    fi
  fi
  sleep 10
done
