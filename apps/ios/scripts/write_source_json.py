#!/usr/bin/env python3
"""Write an AltStore/SideStore source that serves this fork's iOS build.

SideStore re-signs the IPA with the user's own certificate, so the download URL
points at the unsigned asset the iOS workflow publishes. Version fields are read
from the built app's Info.plist rather than from the workflow variables: SideStore
checks the downloaded bundle against them, and a mismatch makes the install fail
after the download.

The source is written next to the IPA and uploaded to the same release, so
`<releases/latest/download/source.json>` always serves the newest build. That URL
is stable, which is what lets SideStore follow this fork without editing its
source list each time.
"""

from __future__ import annotations

import argparse
import datetime
import json
import plistlib
from pathlib import Path

SOURCE_NAME = "CrossDesk fork"
SOURCE_IDENTIFIER = "com.chunkdash.crossdesk.fork.source"
TINT_COLOR = "#5A7BFC"


def read_bundle(app: Path) -> dict[str, str]:
    info_path = app / "Info.plist"
    if not info_path.is_file():
        raise SystemExit(f"missing bundle metadata: {info_path}")
    info = plistlib.loads(info_path.read_bytes())
    required = ("CFBundleShortVersionString", "CFBundleVersion", "CFBundleIdentifier")
    missing = [key for key in required if not info.get(key)]
    if missing:
        raise SystemExit(f"{info_path} lacks {', '.join(missing)}")
    return {
        "short_version": str(info["CFBundleShortVersionString"]),
        "build_version": str(info["CFBundleVersion"]),
        "bundle_id": str(info["CFBundleIdentifier"]),
        "minimum_os": str(info.get("MinimumOSVersion") or ""),
    }


def build_source(*, version: str, bundle: dict[str, str], download_url: str,
                 icon_url: str, ipa_size: int, repository: str,
                 date: str) -> dict:
    return {
        "name": SOURCE_NAME,
        "identifier": SOURCE_IDENTIFIER,
        "subtitle": f"Unsigned builds published from {repository}",
        "description": (
            "Unsigned CrossDesk builds for sideloading. SideStore signs them with "
            "your own certificate. The upstream project is kunkundi/crossdesk; this "
            "source only lists this fork's builds."
        ),
        "iconURL": icon_url,
        "tintColor": TINT_COLOR,
        "apps": [
            {
                "name": "CrossDesk",
                "bundleIdentifier": bundle["bundle_id"],
                "developerName": repository.split("/")[0],
                "subtitle": "Remote desktop client",
                "localizedDescription": (
                    "CrossDesk remote desktop client, rebuilt with this fork's "
                    "changes and published unsigned."
                ),
                "iconURL": icon_url,
                "tintColor": TINT_COLOR,
                "versions": [
                    {
                        "version": bundle["short_version"],
                        "buildVersion": bundle["build_version"],
                        "date": date,
                        "downloadURL": download_url,
                        "size": ipa_size,
                        "minOSVersion": bundle["minimum_os"],
                        # Kept in the release notes rather than the schema: the
                        # upstream version this fork build came from.
                        "localizedDescription": f"Upstream version {version}",
                    }
                ],
            }
        ],
    }


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--app", required=True, help="Path to CrossDeskMobile.app")
    parser.add_argument("--ipa", required=True, help="Path to the packaged .ipa")
    parser.add_argument("--download-url", required=True, help="Public URL of that .ipa")
    parser.add_argument("--icon-url", required=True, help="Public URL of a 1024 icon")
    parser.add_argument("--repository", required=True, help="owner/repo")
    parser.add_argument("--version", required=True,
                        help="Full fork version the IPA was built for, e.g. 1.7.8-1-20261201")
    parser.add_argument("--output", required=True, help="Where to write source.json")
    parser.add_argument("--date", default=None,
                        help="Override the release date (YYYY-MM-DD); defaults to today UTC")
    args = parser.parse_args()

    ipa = Path(args.ipa)
    if not ipa.is_file():
        raise SystemExit(f"missing IPA: {ipa}")
    bundle = read_bundle(Path(args.app))
    date = args.date or datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%d")

    source = build_source(
        version=args.version,
        bundle=bundle,
        download_url=args.download_url,
        icon_url=args.icon_url,
        ipa_size=ipa.stat().st_size,
        repository=args.repository,
        date=date,
    )

    output = Path(args.output)
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_text(json.dumps(source, ensure_ascii=False, indent=2) + "\n")
    print(f"Wrote {output} for {bundle['short_version']} ({bundle['build_version']})")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
