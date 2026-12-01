#ifndef CROSSDESK_PLATFORM_WINDOWS_GUI_PENDING_CONNECT_H_
#define CROSSDESK_PLATFORM_WINDOWS_GUI_PENDING_CONNECT_H_

#include <string>

namespace crossdesk::platform {

// The activation message between CrossDesk processes is payload free on
// purpose (UIPI only lets a notification through). A second launch that wants
// the running GUI to connect to a device queues the target here first and then
// posts that notification.
bool WritePendingConnectRequest(const std::string& remote_id, std::string& error);

// Consumes a queued request. Empty when there is none, it is stale, or the
// device ID is not a 9-digit CrossDesk ID.
std::string TakePendingConnectRequest();

}  // namespace crossdesk::platform

#endif  // CROSSDESK_PLATFORM_WINDOWS_GUI_PENDING_CONNECT_H_
