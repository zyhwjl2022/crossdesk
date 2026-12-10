/*
 * @Author: DI JUNKUN
 * @Date: 2026-09-04
 * Copyright (c) 2026 by DI JUNKUN, All Rights Reserved.
 */

#ifndef _RENDER_H_
#define _RENDER_H_

#include <memory>
#include <string>

namespace crossdesk {

class ConfigCenter;
class GuiApplication;
class UnattendedPower;

// Stable application-facing facade. The Slint application and feature
// controllers remain private implementation details.
class Render {
public:
  Render();
  explicit Render(std::unique_ptr<ConfigCenter> config);
  ~Render();

  Render(const Render &) = delete;
  Render &operator=(const Render &) = delete;

  // connect_remote_id carries a "--connect <device ID>" launch target so
  // the shortcut on the desktop can open a session directly.
  int Run(bool login_launch = false,
          const std::string &connect_remote_id = std::string());
#ifdef _WIN32
  int RunUnattended(void* stop_event, UnattendedPower& power);
#endif

private:
  std::unique_ptr<GuiApplication> application_;
};

} // namespace crossdesk

#endif
