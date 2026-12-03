# winget manifest

Generated, not hand-written: `tools/winget_manifest.py` (docs/LAUNCH.md 4). `release.yml` runs it on every `v*` tag with
the signed `Aimon.exe` and keeps the result as the workflow artifact `winget-manifest`.

By hand, for a published tag:

    python tools/winget_manifest.py --tag v1.2.0 --exe Aimon.exe --out packaging/winget/out
    winget validate --manifest packaging/winget/out/manifests/k/kiiwoom8/Aimon/1.2.0
    winget settings --enable LocalManifestFiles
    winget install --manifest packaging/winget/out/manifests/k/kiiwoom8/Aimon/1.2.0

then copy `manifests/` into a fork of <https://github.com/microsoft/winget-pkgs>, push a branch and open the pull request
(one version per pull request). `Aimon.exe` must be the file attached to that tag's release on
`kiiwoom8/aimon-releases` (its SHA-256 is checked). `packaging/winget/out/` is not committed.
