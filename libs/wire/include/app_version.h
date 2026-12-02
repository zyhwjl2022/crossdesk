/*
 * @Author: DI JUNKUN
 * @Date: 2026-09-28
 * Copyright (c) 2026 by DI JUNKUN, All Rights Reserved.
 */

#ifndef _APP_VERSION_H_
#define _APP_VERSION_H_

#include <optional>
#include <string>
#include <string_view>

namespace crossdesk {

struct VersionInfo {
  std::string version;
  std::string release_name;
  std::string release_notes;
  std::string release_date;
  int patch = -1;
  // Filled by the desktop updater for the installed package variant.
  std::string download_url;
  // True when the download_url was checked and the artifact exists. Fork
  // builds host their own packages, so a missing file means this build has not
  // caught up with the release yet rather than a transient failure.
  bool download_available = true;
  // Set when download_available is false, to explain why in the UI.
  std::string download_unavailable_reason;
  // Opaque signed desktop artifact envelope; ignored by mobile controllers.
  std::string update_envelope;
};

// Shared release parsing and comparison for desktop and mobile controllers.
std::optional<VersionInfo> ParseVersionInfoJSON(std::string_view json);
bool IsValidAppVersion(const std::string& version);

bool IsNewerVersion(const std::string& current, const std::string& latest);

// Pass latest_patch < 0 when patch metadata is unavailable.
bool IsNewerVersionWithMetadata(const std::string& current,
                                const std::string& latest,
                                const std::string& latest_date,
                                int latest_patch);

// Returns the latest release label when the peer is older. Missing or invalid
// peer versions are treated as legacy; the latest release must still be valid.
std::optional<std::string> AvailableAppUpdate(const std::string& current,
                                             const VersionInfo& latest);

// Release tag and file names for a fork's own Windows packages. The build
// workflow publishes exactly these names, and the client derives the download
// URL from the same version, so both sides must agree on the format.
std::string WindowsReleaseTag(const std::string& version);
std::string WindowsReleaseAssetName(const std::string& version, bool portable);
// Asset URL for a GitHub release: <owner>/<repo>, tag, file name.
std::string GitHubReleaseAssetUrl(const std::string& repository,
                                  const std::string& tag,
                                  const std::string& asset_name);

// Local mobile updates use downloads[platform], never the desktop release at
// the root. nullopt means invalid/unavailable metadata; an empty string means
// up to date, otherwise the result is the newer release's display version.
std::optional<std::string> CheckPlatformAppUpdate(const std::string& current,
                                                 std::string_view json,
                                                 const std::string& platform);

}  // namespace crossdesk

#endif
