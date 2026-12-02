#include "window_taskbar.h"

#include <commctrl.h>
#include <propkey.h>
#include <propsys.h>
#include <propvarutil.h>
#include <shellapi.h>
#include <wrl/client.h>

#include <string>

namespace crossdesk {
namespace {

constexpr wchar_t kStreamAppIdPrefix[] = L"CrossDesk.RemoteControl.";
constexpr UINT_PTR kTaskbarSubclassId = 1;

struct TaskbarState {
  IPropertyStore* properties = nullptr;
  std::wstring app_id;
};

void ClearTaskbarProperties(IPropertyStore* properties) {
  const PROPVARIANT empty{};
  properties->SetValue(PKEY_AppUserModel_ID, empty);
  properties->SetValue(PKEY_AppUserModel_PreventPinning, empty);
}

// AppUserModelIDs are opaque strings, but keep one session key to a stable id
// that survives restarts and never contains path separators.
std::wstring StreamAppId(const std::string& session_key) {
  std::wstring app_id(kStreamAppIdPrefix);
  for (const char character : session_key) {
    const bool plain = (character >= '0' && character <= '9') ||
                       (character >= 'a' && character <= 'z') ||
                       (character >= 'A' && character <= 'Z') ||
                       character == '.' || character == '-' || character == '_';
    app_id.push_back(plain ? static_cast<wchar_t>(character) : L'_');
  }
  return app_id;
}

bool ApplyTaskbarIdentity(IPropertyStore* properties,
                          const std::wstring& app_id) {
  // A live session cannot be recreated by launching the executable. Keep
  // pinning on the main application's button instead of creating a shortcut
  // that claims to reopen a remote session but only opens the connection page.
  PROPVARIANT prevent_pinning{};
  InitPropVariantFromBoolean(TRUE, &prevent_pinning);
  HRESULT result = properties->SetValue(PKEY_AppUserModel_PreventPinning,
                                        prevent_pinning);
  PROPVARIANT value{};
  if (SUCCEEDED(result)) result = InitPropVariantFromString(app_id.c_str(), &value);
  if (SUCCEEDED(result)) result = properties->SetValue(PKEY_AppUserModel_ID, value);
  PropVariantClear(&value);
  return SUCCEEDED(result);
}

LRESULT CALLBACK TaskbarSubclassProc(HWND window, UINT message, WPARAM wparam,
                                     LPARAM lparam, UINT_PTR subclass_id,
                                     DWORD_PTR reference_data) {
  auto* state = reinterpret_cast<TaskbarState*>(reference_data);
  if (message == WM_DESTROY) {
    // Window property stores require explicit clearing before destruction.
    ClearTaskbarProperties(state->properties);
  }
  if (message == WM_NCDESTROY) {
    RemoveWindowSubclass(window, TaskbarSubclassProc, subclass_id);
    state->properties->Release();
    delete state;
  }
  return DefSubclassProc(window, message, wparam, lparam);
}

}  // namespace

bool ConfigureWindowsStreamTaskbar(HWND window,
                                   const std::string& session_key) {
  if (!window || !IsWindow(window)) return false;
  const std::wstring app_id = StreamAppId(session_key);

  DWORD_PTR existing = 0;
  if (GetWindowSubclass(window, TaskbarSubclassProc, kTaskbarSubclassId,
                        &existing)) {
    auto* state = reinterpret_cast<TaskbarState*>(existing);
    if (state->app_id == app_id) return true;
    if (!ApplyTaskbarIdentity(state->properties, app_id)) return false;
    state->app_id = app_id;
    return true;
  }

  Microsoft::WRL::ComPtr<IPropertyStore> properties;
  if (FAILED(SHGetPropertyStoreForWindow(window, IID_PPV_ARGS(&properties)))) {
    return false;
  }
  if (!ApplyTaskbarIdentity(properties.Get(), app_id)) {
    ClearTaskbarProperties(properties.Get());
    return false;
  }
  auto* state = new TaskbarState{properties.Get(), app_id};
  if (!SetWindowSubclass(window, TaskbarSubclassProc, kTaskbarSubclassId,
                         reinterpret_cast<DWORD_PTR>(state))) {
    delete state;
    return false;
  }
  // SetValue applies immediately; this store does not require Commit(). The
  // subclass retains the store until this HWND is destroyed, even if Slint
  // later creates a new native window for the same component.
  properties.Detach();
  return true;
}

}  // namespace crossdesk
