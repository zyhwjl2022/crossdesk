#ifndef CROSSDESK_PLATFORM_WINDOWS_GUI_SHORTCUT_H_
#define CROSSDESK_PLATFORM_WINDOWS_GUI_SHORTCUT_H_

#include <filesystem>
#include <string>

namespace crossdesk::platform {

struct ShortcutCreationResult {
  bool ok = false;
  std::filesystem::path path;
  std::string error;
};

// Creates or replaces the desktop shortcut that launches this executable with
// "--connect <remote_id>". The caller validates the device ID; the shortcut
// never stores the device password.
ShortcutCreationResult CreateRemoteConnectionShortcut(
    const std::string& remote_id, const std::string& display_name);

}  // namespace crossdesk::platform

#endif  // CROSSDESK_PLATFORM_WINDOWS_GUI_SHORTCUT_H_
