/*
 * @Author: DI JUNKUN
 * @Date: 2025-11-11
 * Copyright (c) 2025 by DI JUNKUN, All Rights Reserved.
 */

#include "version_checker.h"

#include <httplib.h>
#include <nlohmann/json.hpp>

#include "rd_log.h"
#include "linux_update_download.h"
#ifndef __OHOS__
#include "updater/update_core.h"
#include "updater/update_platform.h"
#endif

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace crossdesk {

namespace {

void LogHttpError(const httplib::Result& result) {
  LOG_WARN("Failed to fetch version.json: error={}, message={}",
           static_cast<int>(result.error()), httplib::to_string(result.error()));
  // The 0.22 header used on Win32 has neither the version-number macro
  // nor the per-request OpenSSL diagnostics.
#if defined(CPPHTTPLIB_OPENSSL_SUPPORT) && defined(CPPHTTPLIB_VERSION_NUM)
  LOG_WARN("version.json SSL error={}, OpenSSL error={}", result.ssl_error(),
           result.ssl_openssl_error());
#endif
}

#if defined(_WIN32)
// Fork builds publish their own Windows packages to a GitHub release instead of
// the upstream download server. Keep reading the upstream manifest so a newer
// upstream release is still detected, but resolve the download to this
// repository and check that the artifact exists: a missing file means this
// build has not caught up with that upstream release yet.
// The tag and file names come from libs/wire so the build workflow and the
// client cannot drift apart; see WindowsReleaseTag/WindowsReleaseAssetName.
std::string ForkReleaseUrl(const std::string& version, bool portable) {
  return GitHubReleaseAssetUrl(
      CROSSDESK_WINDOWS_RELEASE_REPO, WindowsReleaseTag(version),
      WindowsReleaseAssetName(version, portable));
}

// Whether this fork published the artifact. Unknown means the probe could not
// reach GitHub: the caller keeps the download enabled and lets the browser
// decide, rather than claiming the release is missing.
enum class ArtifactPresence { kMissing, kPresent, kUnknown };

ArtifactPresence ProbeForkArtifact(const std::string& url) {
  const std::string path = url.substr(std::string("https://github.com").size());
  httplib::Client cli("https://github.com");
  cli.set_connection_timeout(5);
  cli.set_read_timeout(5);
  cli.set_write_timeout(5);
  cli.set_max_timeout(15000);
  cli.set_follow_location(true);
  // A redirect to the asset host is followed; the body is never read.
  const auto head = cli.Head(path.c_str());
  if (head) {
    if (head->status == 200) return ArtifactPresence::kPresent;
    if (head->status == 404) return ArtifactPresence::kMissing;
  }
  // Some intermediaries reject HEAD; a ranged GET is the fallback.
  const auto ranged =
      cli.Get(path.c_str(), httplib::Headers{{"Range", "bytes=0-0"}});
  if (ranged) {
    if (ranged->status == 200 || ranged->status == 206)
      return ArtifactPresence::kPresent;
    if (ranged->status == 404) return ArtifactPresence::kMissing;
  }
  LOG_WARN("Could not check {} for the Windows update package", url);
  return ArtifactPresence::kUnknown;
}
#endif

#if defined(CPPHTTPLIB_OPENSSL_SUPPORT) && defined(__linux__)
bool PathExists(const std::string& path) {
  if (path.empty()) {
    return false;
  }

  std::error_code ec;
  return std::filesystem::exists(path, ec);
}

std::string GetEnvPathIfExists(const char* key) {
  const char* value = std::getenv(key);
  if (!value) {
    return "";
  }

  const std::string path = value;
  return PathExists(path) ? path : "";
}

std::string FindFirstExistingPath(
    const std::vector<std::string>& candidates) {
  for (const auto& candidate : candidates) {
    if (PathExists(candidate)) {
      return candidate;
    }
  }
  return "";
}

void ConfigureLinuxCaCerts(httplib::Client* cli) {
  const std::string ca_file = [&]() {
    const std::string env_path = GetEnvPathIfExists("SSL_CERT_FILE");
    if (!env_path.empty()) {
      return env_path;
    }

    return FindFirstExistingPath({
        "/etc/ssl/certs/ca-certificates.crt",
        "/etc/pki/tls/certs/ca-bundle.crt",
        "/etc/ssl/cert.pem",
        "/etc/pki/ca-trust/extracted/pem/tls-ca-bundle.pem",
    });
  }();

  const std::string ca_dir = [&]() {
    const std::string env_path = GetEnvPathIfExists("SSL_CERT_DIR");
    if (!env_path.empty()) {
      return env_path;
    }

    return FindFirstExistingPath({
        "/etc/ssl/certs",
        "/etc/pki/tls/certs",
        "/etc/openssl/certs",
    });
  }();

  if (ca_file.empty() && ca_dir.empty()) {
    LOG_WARN("No Linux CA bundle found for version.json request; relying on OpenSSL defaults");
    return;
  }

  cli->set_ca_cert_path(ca_file, ca_dir);
  LOG_DEBUG("Configured version.json TLS CA bundle: file={}, dir={}",
            ca_file.empty() ? "<none>" : ca_file,
            ca_dir.empty() ? "<none>" : ca_dir);
}
#endif

UpdateCheckResult ParseManifest(const std::string& body) {
  try {
    const auto manifest = nlohmann::json::parse(body);
    auto info = ParseVersionInfo(manifest);
    if (info) {
#if defined(__OHOS__)
      // A Linux package cannot be installed by Harmony's package manager.
      // Until the manifest has a Harmony artifact, use the release website.
      info->download_url = "https://crossdesk.cn";
#elif defined(__linux__)
      std::string architecture;
#if defined(__x86_64__)
      architecture = "amd64";
#elif defined(__aarch64__)
      architecture = "arm64";
#endif
      std::error_code error;
      const auto executable = std::filesystem::read_symlink("/proc/self/exe", error);
      info->download_url = LinuxUpdateDownloadUrl(
          manifest, *info, architecture,
          error ? std::filesystem::path{} : executable.parent_path());
#endif
#ifndef __OHOS__
      const auto platform = updater::PlatformKey(updater::ExecutablePath(),
#if CROSSDESK_PORTABLE
                                                 true
#else
                                                 false
#endif
      );
#if defined(_WIN32)
      // Never download the upstream package: it does not contain this fork's
      // changes. Point at our own release and probe for the file.
      (void)platform;
      info->download_url = ForkReleaseUrl(info->version,
#if CROSSDESK_PORTABLE
                                          true
#else
                                          false
#endif
      );
      info->update_envelope.clear();
      switch (ProbeForkArtifact(info->download_url)) {
        case ArtifactPresence::kPresent:
          LOG_INFO("Windows update available from this repository: {}",
                   info->download_url);
          break;
        case ArtifactPresence::kMissing:
          // The upstream release exists but this fork has not built it.
          info->download_available = false;
          info->download_unavailable_reason = "upstream-not-merged";
          LOG_INFO("Upstream {} has no matching build in this repository: {}",
                   info->version, info->download_url);
          break;
        case ArtifactPresence::kUnknown:
          // Unreachable probe is not proof of a missing package.
          LOG_WARN(
              "Could not confirm the Windows update package for upstream {}; "
              "leaving the download enabled",
              info->version);
          break;
      }
#elif !defined(__linux__)
      info->download_url = updater::DownloadUrl(manifest.dump(), platform, info->version);
#endif
#if !CROSSDESK_PORTABLE
      if (updater::DownloadUrl(manifest.dump(), platform, info->version) != "https://crossdesk.cn")
        info->update_envelope = updater::SignedDownload(manifest.dump(), platform);
#endif
#endif
      LOG_INFO("Fetched version.json: latest_version={}, releaseDate={}, patch={}",
               info->version, info->release_date, info->patch);
      return std::move(*info);
    }
    LOG_WARN("version.json does not contain a valid version");
  } catch (const std::exception& e) {
    LOG_WARN("Failed to parse version.json: {}", e.what());
  }
  return UpdateCheckError::Failed;
}

}  // namespace

UpdateCheckResult CheckUpdateViaProxy(const HttpProxyRoute& proxy) {
  if (!proxy.valid) return UpdateCheckError::Failed;
  if (proxy.url.empty()) return CheckUpdate();
  std::string body;
  const auto result = GetViaProxy(proxy, std::string("https://") + kUpdateServerHost + "/version.json",
      true, 15, [&](const char* bytes, size_t n) {
        if (n > 1024 * 1024 - body.size()) return false;
        body.append(bytes, n);
        return true;
      });
  if (result.ok) return ParseManifest(body);
  LOG_WARN("Proxied version check failed: CONNECT={} HTTP={}", result.connect_status, result.status);
  return result.certificate_error ? UpdateCheckError::CertificateVerification : UpdateCheckError::Failed;
}

UpdateCheckResult CheckUpdate() {
  httplib::Client cli(std::string("https://") + kUpdateServerHost);

  cli.set_connection_timeout(5);
  cli.set_read_timeout(5);
  cli.set_write_timeout(5);
  cli.set_max_timeout(std::chrono::seconds(15));
  cli.set_follow_location(true);

#if defined(CPPHTTPLIB_OPENSSL_SUPPORT) && defined(__linux__)
  ConfigureLinuxCaCerts(&cli);
#endif

  auto res = cli.Get("/version.json");
  if (res) {
    if (res->status == 200) {
    return ParseManifest(res->body);
    } else {
      LOG_WARN("Failed to fetch version.json: HTTP status={}", res->status);
    }
  } else {
    LogHttpError(res);
    if (res.error() == httplib::Error::SSLServerVerification ||
        res.error() == httplib::Error::SSLServerHostnameVerification) {
      return UpdateCheckError::CertificateVerification;
    }
  }
  return UpdateCheckError::Failed;
}

}  // namespace crossdesk
