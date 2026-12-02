#ifndef CROSSDESK_WINDOWS_WINDOW_TASKBAR_H_
#define CROSSDESK_WINDOWS_WINDOW_TASKBAR_H_

#include <windows.h>

#include <string>

namespace crossdesk {

// Give one remote session its own taskbar group: the window gets an
// AppUserModelID derived from session_key, so Windows 11 does not merge the
// windows of different connections into a single taskbar button. The main
// window keeps the executable's implicit id. Call on the UI thread before
// showing the native window; repeated calls are harmless, including after
// hide/show, and a different key updates the existing window in place.
bool ConfigureWindowsStreamTaskbar(HWND window, const std::string& session_key);

}  // namespace crossdesk

#endif  // CROSSDESK_WINDOWS_WINDOW_TASKBAR_H_
