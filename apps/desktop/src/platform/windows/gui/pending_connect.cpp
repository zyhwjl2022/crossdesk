#include "pending_connect.h"

#include <windows.h>

#include <charconv>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <system_error>

#include "platform/path_backend.h"

namespace crossdesk::platform {
namespace {

constexpr char kVersion[] = "v1";
// The running GUI polls within one tick; this window only prevents a request
// left over from an earlier launch from connecting unexpectedly.
constexpr std::int64_t kMaxAgeMs = 60 * 1000;

std::filesystem::path RequestPath() {
  return GetCachePath("CrossDesk") / "pending_connect.txt";
}

bool IsDeviceId(const std::string& value) {
  if (value.size() != 9) return false;
  for (const char character : value)
    if (character < '0' || character > '9') return false;
  return true;
}

std::int64_t NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

}  // namespace

bool WritePendingConnectRequest(const std::string& remote_id,
                                std::string& error) {
  error.clear();
  if (!IsDeviceId(remote_id)) {
    error = "invalid device ID";
    return false;
  }
  const auto path = RequestPath();
  std::error_code code;
  std::filesystem::create_directories(path.parent_path(), code);
  if (code) {
    error = "cannot create the cache directory: " + code.message();
    return false;
  }
  auto temporary = path;
  temporary += L".tmp";
  {
    std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
    if (!out) {
      error = "cannot open the connect request";
      return false;
    }
    out << kVersion << '\n' << NowMs() << '\n' << remote_id << '\n';
    out.flush();
    if (!out) {
      error = "cannot write the connect request";
      return false;
    }
  }
  if (!MoveFileExW(temporary.c_str(), path.c_str(),
                   MOVEFILE_REPLACE_EXISTING)) {
    std::filesystem::remove(temporary, code);
    error = "cannot publish the connect request, error=" +
            std::to_string(GetLastError());
    return false;
  }
  return true;
}

std::string TakePendingConnectRequest() {
  const auto path = RequestPath();
  std::error_code code;
  if (!std::filesystem::exists(path, code)) return {};

  std::string content;
  {
    std::ifstream in(path, std::ios::binary);
    if (in) {
      content.assign(std::istreambuf_iterator<char>(in),
                     std::istreambuf_iterator<char>());
    }
  }
  // Consume once: a request must never apply to a later launch.
  std::filesystem::remove(path, code);

  const auto first = content.find('\n');
  if (first == std::string::npos || content.substr(0, first) != kVersion)
    return {};
  const auto second = content.find('\n', first + 1);
  if (second == std::string::npos) return {};

  std::int64_t created = 0;
  const std::string stamp = content.substr(first + 1, second - first - 1);
  const auto parsed =
      std::from_chars(stamp.data(), stamp.data() + stamp.size(), created);
  if (parsed.ec != std::errc{} || parsed.ptr != stamp.data() + stamp.size())
    return {};

  std::string remote_id = content.substr(second + 1);
  while (!remote_id.empty() &&
         (remote_id.back() == '\n' || remote_id.back() == '\r'))
    remote_id.pop_back();
  if (!IsDeviceId(remote_id)) return {};

  const std::int64_t age = NowMs() - created;
  if (age < -5000 || age > kMaxAgeMs) return {};
  return remote_id;
}

}  // namespace crossdesk::platform
