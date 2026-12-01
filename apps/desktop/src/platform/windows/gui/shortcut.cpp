#include "shortcut.h"

#include <windows.h>

#include <objbase.h>
#include <shlguid.h>
#include <shlobj.h>
#include <shobjidl.h>

#include <cstdio>
#include <cwchar>
#include <string>

#include "platform/windows/executable_path.h"
#include "rd_log.h"

namespace crossdesk::platform {
namespace {

std::wstring ToWide(const std::string& value) {
  if (value.empty()) return {};
  const int size = MultiByteToWideChar(CP_UTF8, 0, value.c_str(),
                                       static_cast<int>(value.size()), nullptr, 0);
  if (size <= 0) return {};
  std::wstring result(static_cast<size_t>(size), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, value.c_str(), static_cast<int>(value.size()),
                      result.data(), size);
  return result;
}

std::string HResultText(HRESULT result) {
  char buffer[16];
  std::snprintf(buffer, sizeof(buffer), "0x%08X",
                static_cast<unsigned int>(result));
  return buffer;
}

// Balances only the initialization this call owns; a thread already in the
// multi-threaded apartment can still create the shell link object.
class ComApartment {
 public:
  ComApartment() : result_(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)) {}
  ~ComApartment() {
    if (SUCCEEDED(result_)) CoUninitialize();
  }
  ComApartment(const ComApartment&) = delete;
  ComApartment& operator=(const ComApartment&) = delete;

  bool ready() const {
    return SUCCEEDED(result_) || result_ == RPC_E_CHANGED_MODE;
  }
  HRESULT result() const { return result_; }

 private:
  HRESULT result_;
};

std::filesystem::path DesktopDirectory() {
  PWSTR raw = nullptr;
  if (FAILED(SHGetKnownFolderPath(FOLDERID_Desktop, KF_FLAG_DEFAULT, nullptr,
                                  &raw)))
    return {};
  std::filesystem::path path(raw);
  CoTaskMemFree(raw);
  return path;
}

// Windows rejects these characters in a file name; a device alias is free
// text, so replace them instead of failing the whole request.
std::wstring SanitizeFileName(const std::wstring& name) {
  std::wstring cleaned;
  cleaned.reserve(name.size());
  for (const wchar_t character : name) {
    if (character < 32 || std::wcschr(L"\\/:*?\"<>|", character) != nullptr)
      cleaned.push_back(L'_');
    else
      cleaned.push_back(character);
  }
  while (!cleaned.empty() &&
         (cleaned.back() == L'.' || cleaned.back() == L' '))
    cleaned.pop_back();
  if (cleaned.size() > 60) cleaned.resize(60);
  return cleaned;
}

}  // namespace

ShortcutCreationResult CreateRemoteConnectionShortcut(
    const std::string& remote_id, const std::string& display_name) {
  ShortcutCreationResult result;
  const ComApartment apartment;
  if (!apartment.ready()) {
    result.error = "COM initialization failed: " + HResultText(apartment.result());
    return result;
  }

  const auto desktop = DesktopDirectory();
  if (desktop.empty()) {
    result.error = "Could not resolve the desktop folder";
    return result;
  }
  const std::wstring executable = CurrentExecutablePath();
  if (executable.empty()) {
    result.error = "Could not resolve this executable";
    return result;
  }

  std::wstring label = SanitizeFileName(ToWide(display_name));
  if (label.empty()) label = ToWide(remote_id);
  const std::filesystem::path shortcut_path =
      desktop / (L"CrossDesk - " + label + L".lnk");
  const std::wstring arguments = L"--connect " + ToWide(remote_id);

  IShellLinkW* link = nullptr;
  HRESULT status = CoCreateInstance(CLSID_ShellLink, nullptr,
                                    CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link));
  if (FAILED(status) || link == nullptr) {
    result.error = "Could not create the shell link: " + HResultText(status);
    return result;
  }

  // The shortcut launches the current executable with the device ID only; the
  // password stays in the encrypted recent-connection record.
  status = link->SetPath(executable.c_str());
  if (SUCCEEDED(status)) status = link->SetArguments(arguments.c_str());
  if (SUCCEEDED(status)) {
    const std::wstring directory =
        std::filesystem::path(executable).parent_path().wstring();
    status = link->SetWorkingDirectory(directory.c_str());
  }
  if (SUCCEEDED(status)) {
    const std::wstring description = L"CrossDesk - " + label;
    status = link->SetDescription(description.c_str());
  }
  if (SUCCEEDED(status)) status = link->SetIconLocation(executable.c_str(), 0);

  IPersistFile* file = nullptr;
  if (SUCCEEDED(status))
    status = link->QueryInterface(IID_PPV_ARGS(&file));
  if (SUCCEEDED(status) && file != nullptr) {
    status = file->Save(shortcut_path.c_str(), TRUE);
  } else if (SUCCEEDED(status)) {
    status = E_NOINTERFACE;
  }
  if (file != nullptr) file->Release();
  link->Release();

  if (FAILED(status)) {
    DeleteFileW(shortcut_path.c_str());
    result.error = "Could not save the shortcut: " + HResultText(status);
    return result;
  }
  result.ok = true;
  result.path = shortcut_path;
  // The GUI target builds as C++20, where u8string() is char8_t and cannot be
  // formatted as a narrow string. The device ID is enough to identify the
  // request in the log.
  LOG_INFO("Created connection shortcut for {}", remote_id);
  return result;
}

}  // namespace crossdesk::platform
