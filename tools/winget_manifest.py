#!/usr/bin/env python3
"""winget_manifest.py - the winget manifest set of one Aimon release (docs/LAUNCH.md 4).

  python3 tools/winget_manifest.py --tag v1.1.0 --exe Aimon.exe --out winget-manifest
  python3 tools/winget_manifest.py --version 1.1.0 --url https://.../Aimon.exe --sha256 <hex> --out dir

release.yml runs the first form on every v* tag (the signed Aimon.exe of that release) and keeps the folder as the
workflow artifact `winget-manifest`. The output is the folder layout winget-pkgs wants,
manifests/k/kiiwoom8/Aimon/<version>/, with the three files a multi-file manifest needs plus the Korean locale:
Kiiwoom8.Aimon.yaml (version), .installer.yaml, .locale.en-US.yaml (default locale), .locale.ko-KR.yaml.

winget needs an immutable URL: the rolling `latest` release changes its hash on every push, so only a tagged release
(tools/mirror_release.sh publishes it on kiiwoom8/aimon-releases as well) can be listed. The text fields come from
packaging/store/ (the same descriptions as the Microsoft Store listing); PackageVersion = the tag without its `v`.
Standard library only.
"""
import argparse
import datetime
import hashlib
import os
import re
import sys

ID = "kiiwoom8.Aimon"
SCHEMA = "1.6.0"
REPO = "kiiwoom8/aimon-releases"
BASE = "https://github.com/" + REPO + "/releases/download/"


def q(s):
    """a YAML double-quoted scalar"""
    return '"' + s.replace("\\", "\\\\").replace('"', '\\"') + '"'


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest().upper()


def files(version, url, sha, date):
    head = "# Created by tools/winget_manifest.py (kiiwoom8/aimon); schema %s\n" % SCHEMA
    schema = "# yaml-language-server: $schema=https://aka.ms/winget-manifest.%s.%s.schema.json\n\n"
    ver = (head + schema % ("version", SCHEMA) +
           "PackageIdentifier: %s\nPackageVersion: %s\nDefaultLocale: en-US\nManifestType: version\nManifestVersion: %s\n"
           % (ID, version, SCHEMA))
    # One portable exe (winget 1.3+): winget copies Aimon.exe into its portable folder and links the command alias.
    # It is a 32-bit build that runs on x64 and Arm64 Windows 10 1809 or later.
    inst = (head + schema % ("installer", SCHEMA) +
            "PackageIdentifier: %s\nPackageVersion: %s\nInstallerLocale: en-US\nMinimumOSVersion: 10.0.17763.0\n"
            "InstallerType: portable\nScope: user\nCommands:\n- aimon\nReleaseDate: %s\nInstallers:\n"
            "- Architecture: x86\n  InstallerUrl: %s\n  InstallerSha256: %s\nManifestType: installer\nManifestVersion: %s\n"
            % (ID, version, date, url, sha, SCHEMA))
    common = ("PackageIdentifier: %s\nPackageVersion: %s\n" % (ID, version))
    en = (head + schema % ("defaultLocale", SCHEMA) + common +
          "PackageLocale: en-US\nPublisher: Aimon\nPublisherUrl: https://github.com/kiiwoom8\n"
          "PackageName: Aimon\nPackageUrl: https://github.com/%s\nLicense: Freeware\n"
          "ShortDescription: A cyber pet that lives on your desktop and on your phone, with vim-style keyboard control of the mouse.\n"
          "Description: |-\n"
          "  Aimon is a pet that walks on your screen and follows you from your PC to your phone with one Google account.\n"
          "  Its Vim module drives the mouse from the keyboard: click hints through UI Automation, scrolling and text\n"
          "  shortcuts. Aimon updates itself from its GitHub release.\n"
          "Moniker: aimon\nTags:\n- pet\n- desktop-pet\n- vim\n- keyboard\n- mouse\n- productivity\n"
          "ManifestType: defaultLocale\nManifestVersion: %s\n" % (REPO, SCHEMA))
    ko = (head + schema % ("locale", SCHEMA) + common +
          "PackageLocale: ko-KR\nPublisher: Aimon\nPackageName: 아이몬\n"
          "ShortDescription: 데스크톱과 폰에서 함께 사는 사이버 펫. 키보드로 마우스를 조작하는 Vim 모듈도 있어요.\n"
          "Description: |-\n"
          "  아이몬은 화면 위를 돌아다니는 펫이에요. 같은 Google 계정으로 PC에서 폰으로 따라와요.\n"
          "  Vim 모듈은 키보드로 마우스를 움직여요: UI 자동화 기반 클릭 힌트, 스크롤, 텍스트 바로가기.\n"
          "ManifestType: locale\nManifestVersion: %s\n" % SCHEMA)
    return {ID + ".yaml": ver, ID + ".installer.yaml": inst, ID + ".locale.en-US.yaml": en, ID + ".locale.ko-KR.yaml": ko}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--tag", help="release tag, e.g. v1.1.0 (gives the version and the URL)")
    ap.add_argument("--version")
    ap.add_argument("--url")
    ap.add_argument("--exe", help="the released Aimon.exe (its SHA-256 goes in the manifest)")
    ap.add_argument("--sha256")
    ap.add_argument("--date", default=datetime.date.today().isoformat(), help="ReleaseDate YYYY-MM-DD")
    ap.add_argument("--out", required=True)
    a = ap.parse_args()
    version = a.version or (a.tag or "").lstrip("v")
    if not re.fullmatch(r"\d+(\.\d+){1,3}", version):
        sys.exit("a numeric version is needed (--tag v1.2.3 or --version 1.2.3), got %r" % version)
    url = a.url or (BASE + a.tag + "/Aimon.exe" if a.tag else None)
    if not url:
        sys.exit("--url or --tag is needed")
    sha = (a.sha256 or (sha256(a.exe) if a.exe else "")).upper()
    if not re.fullmatch(r"[0-9A-F]{64}", sha):
        sys.exit("--exe or --sha256 (64 hex) is needed")
    out = os.path.join(a.out, "manifests", "k", "kiiwoom8", "Aimon", version)
    os.makedirs(out, exist_ok=True)
    for name, text in files(version, url, sha, a.date).items():
        with open(os.path.join(out, name), "w", encoding="utf-8", newline="\n") as f:
            f.write(text)
    print("wrote %s (%s, %s)" % (out, version, sha))


if __name__ == "__main__":
    main()
