# Public launch: signing, stores, winget, status

Research of 2026-12-04 (sources are linked per fact; prices move, so look again before paying). Kim approved: code signing of Aimon.exe, Microsoft Store, Google Play and winget listings, a public status page and server alerts. Kim is an individual in South Korea. What CI does is marked **CI**; what only Kim can do (accounts, payments, ID checks) is marked **Kim**.

## 0. Summary

| Piece | Route that fits Kim | Cost | Blocking? |
|---|---|---|---|
| Microsoft Store | Individual account, **MSIX** (full trust), Store signs it | free | no |
| Windows signing of `Aimon.exe` (GitHub download) | Azure Artifact Signing is **not open to an individual in Korea**; use an individual-validated (IV) certificate with cloud signing (SSL.com eSigner) | about $129 a year + the eSigner plan | optional at first |
| Google Play | Personal account, **AAB** `play` build, closed test with 12 testers for 14 days first | $25 once | **yes: target API 36 (3.2)** |
| winget | portable `Aimon.exe` manifest, PR to `microsoft/winget-pkgs` | free | needs a tagged release |
| Status page + alerts | `web/static/status.html` + `server-monitor/` (Apps Script mail) | free | needs the monitor project created |

Kim's steps in order: section 9.

## 1. Windows code signing

### 1.1 Azure Artifact Signing (formerly Trusted Signing)

- Price: Basic $9.99 a month (5,000 signatures), Premium $99.99 a month; billing starts when the account is created, not pro-rated, and a free or trial Azure subscription is refused. [Azure pricing](https://azure.microsoft.com/en-us/products/artifact-signing)
- Eligibility: public-trust certificates for **organizations** in the US, Canada, EU, UK, Australia, New Zealand, Japan, **South Korea**, Singapore, Switzerland, Norway and Israel; **individual developers only in the US or Canada**. An individual needs an Azure billing account of type Individual whose legal name matches the ID. [Quickstart](https://learn.microsoft.com/en-us/azure/artifact-signing/quickstart), Azure region Korea Central exists.
- So Kim as an individual in Korea cannot use it. It becomes possible only through a registered business (사업자) as an *organization* (validation takes 1 to 30 business days per [Microsoft](https://my-ssl.com/learn/code-signing-certificate-providers); the documents a Korean business needs are not listed on the pages read: ask Microsoft's validation team before paying).
- SmartScreen: no instant trust; reputation builds with clean downloads under the same signing identity. [Microsoft](https://learn.microsoft.com/en-us/windows/apps/package-and-deploy/code-signing-options)
- **CI** supports it already (below), so the day Kim has an eligible organization only secrets are needed.

### 1.2 OV / IV certificate with cloud signing (the route open to Kim)

- Individuals can buy: SSL.com **IV** (Individual Validation, government ID, no company) $129 a year, [page](https://www.ssl.com/products/software-integrity/code-signing/iv/); Certum Cloud Code Signing Individual about $139 a year, any country except sanctioned ones (ID photo, face scan, a utility bill for the address; mobile bills are refused), 2 to 4 business days, [reseller page](https://www.sslmentor.com/certum/certumcodecloudindividual). Sectigo and GlobalSign sell to organizations (GlobalSign: only).
- Since 2026-02-23 / 2026-03-01 a code signing certificate is valid at most 459 to 460 days and the private key must live in hardware (token or cloud HSM): there is **no downloadable PFX any more**, so "signtool with a PFX from secrets" does not exist for a new certificate. [Sectigo](https://www.sectigo.com/ssl-certificates-tls/code-signing)
- CI-friendly: SSL.com **eSigner** (cloud HSM, an action `sslcom/esigner-codesign` signs with username, password, credential id and the TOTP secret). Certum's SimplySign needs a mobile OTP per session and is awkward in CI. eSigner is sold as a plan next to the certificate (the signing subscription price was not readable on the page: check the SSL.com checkout).
- EV ($349 to $400+) is not worth it: since 2024 EV gets no instant SmartScreen bypass either. [Microsoft](https://learn.microsoft.com/en-us/windows/apps/package-and-deploy/code-signing-options)
- SmartScreen with OV/IV: a warning "until the file or the publisher certificate accumulates reputation": weeks and hundreds of clean installs. A signature shows the verified name instead of "Unknown publisher" and keeps reputation across releases (every release signed with the same identity; the exe is timestamped). A renewed certificate may restart reputation.

### 1.3 Recommendation

1. Ship through the **Microsoft Store first** (section 2): an MSIX is signed by Microsoft for free and gets no SmartScreen warning at all.
2. Buy the SSL.com IV certificate with eSigner when GitHub downloads and winget matter (winget's validation also scans the exe), or use Azure Artifact Signing if Kim gets an eligible organization.
3. The self-update (`update.c`) is not affected: `release.yml` computes `Aimon.exe.sha256` on the **signed** file, the PC checks that hash, and Aimon.exe is signed once per release by the sign job.

### 1.4 What CI does (`.github/workflows/release.yml`)

`build` (Linux) -> `sign` (Windows) -> `publish` (Linux). `sign` runs only when one of the variables `AZURE_SIGN_ACCOUNT`, `ESIGNER` (= `1`) or `STORE_IDENTITY_NAME` exists, so until then every release goes straight from `build` to `publish` unsigned, as before, without a Windows runner. It signs `Aimon.exe` and verifies the signature (valid and timestamped) **only when its secrets exist**; otherwise it prints a warning and the release is the unsigned file. Which path runs:

| Path | GitHub secrets | GitHub variables (Settings > Secrets and variables > Actions > Variables) |
|---|---|---|
| Azure Artifact Signing (`azure/login@v3`, `azure/artifact-signing-action@v2`, federated credential, role *Artifact Signing Certificate Profile Signer*) | `AZURE_CLIENT_ID`, `AZURE_TENANT_ID`, `AZURE_SUBSCRIPTION_ID` | `AZURE_SIGN_ENDPOINT` (e.g. `https://krc.codesigning.azure.net/`), `AZURE_SIGN_ACCOUNT`, `AZURE_SIGN_PROFILE` |
| SSL.com eSigner (used when `AZURE_SIGN_ACCOUNT` is empty) | `ES_USERNAME`, `ES_PASSWORD`, `ES_CREDENTIAL_ID`, `ES_TOTP_SECRET` | `ESIGNER` = `1` (a job condition cannot read secrets) |

Azure sign-in setup: <https://github.com/Azure/artifact-signing-action/blob/main/docs/OIDC.md>. eSigner TOTP setup: <https://www.ssl.com/how-to/automate-esigner-ev-code-signing>. Secrets are never in git, docs or logs; the keys are not printed.

## 2. Microsoft Store

- **Registration (Kim):** <https://storedeveloper.microsoft.com> > Get started for free > Individual developer: Microsoft account, government ID plus selfie on a phone, profile. **Free** (the $19 fee was waived on 2025-09-10 for individuals, "nearly 200 markets": check that South Korea is offered at sign-up). Only this entry point gives the free flow. [Microsoft Learn](https://learn.microsoft.com/en-us/windows/apps/publish/whats-new-individual-developer)
- **Package type:** two ways to list a Win32 app: (a) **MSIX**: Microsoft re-signs it, no certificate, Store updates; (b) an **EXE/MSI installer** from Aimon's own URL: it must be a silent, offline, standalone *installer*, with the installer and every PE file signed by a Microsoft-trusted CA, and the app updates itself. [Distribution paths](https://learn.microsoft.com/en-us/windows/apps/package-and-deploy/choose-distribution-path), [MSI/EXE requirements](https://learn.microsoft.com/en-us/windows/apps/publish/publish-your-app/msi/app-package-requirements). Aimon is a portable exe without an installer, so **MSIX** is chosen: nothing to buy, nothing to host.
- **Store flavour (CI):** `make EXTRA_CFLAGS=-DAIMON_STORE` builds `Aimon-store.exe`. `update.c` then never checks, downloads or installs (`update_start`, `update_auto_start`, `update_on_timer`), the 설정 > 이 PC card says "Microsoft Store가 업데이트해요" and greys its button (`st` = `store`). `tools/check_store_build.py` fails the build if the define did not take (it looks for `g_store_marker`, a string `update.c` compiles only under the define). Windows' normal build is unchanged.
- **MSIX (CI):** the `sign` job runs `packaging/msix/make_msix.ps1` (Windows SDK `makeappx`, manifest `packaging/msix/AppxManifest.xml.in`: full trust `runFullTrust`, x86, Windows 10 1809+, a `windows.startupTask`, logos from the ChatGPT icon resized by `make_assets.py`) and keeps `aimon-store.msix` as the workflow artifact `aimon-store-msix` (30 days). It is unsigned on purpose. It runs only when the repository variables `STORE_IDENTITY_NAME`, `STORE_PUBLISHER` (and `STORE_PUBLISHER_DISPLAY`) exist; the version is `major.minor.<run number>.0` (the Store needs a last part of 0 and a rising number). **Not tried on a Store-installed copy yet** (no Store account): the package builds with `makeappx`, but its first run under MSIX is untested.
- **Policy points that touch Aimon** ([Store Policies 7.20, effective 2026-10-22](https://learn.microsoft.com/en-us/windows/apps/publish/store-policies)):
  - 10.2.9: only the EXE/MSI route needs signing and a silent installer; **MSIX does not**.
  - Self-update: a Store package must not replace itself (the Store updates MSIX); the Store flavour has it off. The packs Aimon downloads (`aimon_packs.c`) are pictures and tables, not code, so policy 10.2.2 (no downloaded code that changes functionality) is not touched; say so in the certification notes.
  - 10.2.8: changing Windows settings needs supported methods and consent. Aimon's touchpad switch sends Ctrl+Win+F24 and the Vim module reads keys through a low-level keyboard hook: list both in the certification notes (the touchpad switch is the user's own setting, `touchpad_hotkey`).
  - Always-on-top pet window and the keyboard hook: no rule forbids them; reviewers look for keylogging, so state that keys are used locally to move the pointer and never sent anywhere (privacy-answers.md).
  - 10.8.1/10.8.3: if **paid coins** ever open (`PAID_ON`, docs/SERVER.md) the Store may count Aimon as a game: games must use the Store's in-product purchase API; an individual account cannot require financial information. Keep paid coins off in the Store build until decided.
  - UIAccess (`make uiaccess`) cannot be part of an MSIX: the Store build has no hints above the Start menu and notifications.
  - Start with Windows: a packaged app's `HKCU\...\Run` value is virtualised, so the Store build needs `StartupTask.RequestEnableAsync`; the manifest declares the task (disabled), the code does not request it yet: **TODO** (`tray.c` start-with-Windows switch). Until then the user enables it in Task Manager > Startup apps.
  - Settings: the exe directory is read-only in MSIX, so `config.c` already falls back to `%APPDATA%\vim mouse`.
- **Listing (Kim, Partner Center):** create the app (reserve the name 아이몬 / Aimon), Product identity page gives the three values for the variables above, upload `aimon-store.msix`, pricing free, age rating (IARC questionnaire), privacy policy URL, texts from `packaging/store/listing.*.md`, certification notes (privacy-answers.md), screenshots. Certification takes days.

## 3. Google Play

1. **Account (Kim):** <https://play.google.com/console/signup>: personal account, one-time **$25**, ID verification, a phone. [Play Console help](https://support.google.com/googleplay/android-developer/answer/6112435)
2. **Closed testing (Kim):** a personal account created after 2023-11-13 must run a **closed test with at least 12 testers opted in continuously for 14 days** before Production opens, then apply for production access (Dashboard > Apply for production; review usually 7 days or less). Internal testing is optional first. [Requirements](https://support.google.com/googleplay/android-developer/answer/14151465) An organization account is exempt; Kim would need a D-U-N-S-registered business for that. Plan: 12 friends with Google accounts join the closed track in week 1, wait 14 days, apply.
3. **Target API:** since **2026-08-31** new apps and updates must target **Android 16 (API 36)**. `android/app/build.gradle.kts` is on `compileSdk`/`targetSdk` 34 with AGP 8.5.2, so Play **rejects the bundle today**. [Target API requirements](https://support.google.com/googleplay/android-developer/answer/11926878) This is a migration of its own (AGP/Gradle/compileSdk 36, forced edge-to-edge from 35, foreground-service and overlay behaviour changes, the CI emulator tests) and is **not done here**. The GitHub APK stays on 34 (its silent self-update needs 34 to 36; Android 17 needs 35+, docs/ANDROID.md).
4. **Build (CI, `android.yml`, after the release so the APK path is untouched):** `gradle bundlePlay` builds the `play` build type: `BuildConfig.SELF_UPDATE` false (`Updater.check` returns before doing anything), and `src/play/AndroidManifest.xml` removes `REQUEST_INSTALL_PACKAGES` and `UPDATE_PACKAGES_WITHOUT_USER_ACTION`. The step fails if the bundle still asks for the first. If the secrets `PLAY_UPLOAD_KEYSTORE_B64`, `PLAY_UPLOAD_KEYSTORE_PW`, `PLAY_UPLOAD_KEY_ALIAS` exist, `jarsigner` signs it with the **upload key** and the artifact `aimon-play-aab` (30 days) is what Kim uploads; without them the step warns and skips. Create the key once (Kim, on his PC; keep the file safe, it is not in git): `keytool -genkeypair -v -keystore aimon-upload.p12 -storetype PKCS12 -alias upload -keyalg RSA -keysize 2048 -validity 10000`, then `base64 -w0 aimon-upload.p12` into the secret.
5. **Play App Signing:** Google keeps the real app-signing key and re-signs; the upload key only proves uploads. The Play app is therefore signed differently from the GitHub APK (`aimon.p12`): a phone that has one cannot update to the other, uninstall first (same package name). Tell sideload users to stay on the GitHub APK. [Play App Signing](https://support.google.com/googleplay/android-developer/answer/9842756)
6. **Self-update is not allowed on Play:** `REQUEST_INSTALL_PACKAGES` is only for apps whose core purpose is installing packages (browsers, file managers, device management, backup); Aimon is not one, and Play apps may not update themselves outside Play ([policy](https://support.google.com/googleplay/android-developer/answer/12085295), Device and Network Abuse). The Play build has it off; Play updates it.
7. **Permissions and declarations (Kim, Play Console > App content), answers in `packaging/store/privacy-answers.md`:**
   - `SYSTEM_ALERT_WINDOW` ("Display over other apps"): a special permission the user grants in Android's screen; Play has no form for it but reviews that the overlay is the core feature and that the app sends the user to the settings page (it does, once) and works when declined (the web page still opens). [Permissions policy](https://support.google.com/googleplay/android-developer/answer/16558241)
   - Foreground services (Android 14+): `specialUse` for the pet and `mediaProjection` for screen recording each need a description, the user impact of interruption and a **video** of the feature; `specialUse` text is the manifest property (`PROPERTY_SPECIAL_USE_FGS_SUBTYPE`). [Foreground service declaration](https://support.google.com/googleplay/android-developer/answer/13392821)
   - Accessibility: Aimon's Android app has **no** AccessibilityService, so no declaration (Aimon is not an accessibility tool and must never set the flag). The Windows Vim module uses UI Automation, which is not Play.
   - Data safety form, privacy policy URL, content rating, target audience 13+, ads none, **account deletion** (in-app path and web link: 설정 -> 계정 -> 계정 삭제, privacy-answers.md) and "App access": reviewers need a working Google sign-in, so give Play a **test Google account** (Kim creates it; never in git).
   - Google Play may judge an app that is "a web page in a WebView" as minimal functionality: Aimon's native overlay pet, bubble and screen recorder are the core; say so in the description (already in `listing.*.md`).

## 4. winget

- **Manifest rules** ([schema 1.6](https://github.com/microsoft/winget-pkgs/blob/master/doc/manifest/schema/1.7.0/installer.md), [authoring](https://github.com/microsoft/winget-pkgs/blob/master/doc/Authoring.md)): a multi-file manifest (version, default locale, installer, plus other locales); `InstallerType: portable` is supported from winget 1.3 for a single exe at a fixed URL (a zip needs `InstallerType: zip`, `NestedInstallerType: portable`, `NestedInstallerFiles`, `PortableCommandAlias`); the URL must be **immutable** (its SHA-256 is checked), so only a **tagged** release qualifies, not the rolling `latest`; one version per pull request; folder `manifests/k/kiiwoom8/Aimon/<version>/`.
- **Script (CI):** `tools/winget_manifest.py --tag v1.2.0 --exe Aimon.exe --out winget-manifest` writes the four files (`kiiwoom8.Aimon`: x86 portable exe, command `aimon`, URL on the public mirror `kiiwoom8/aimon-releases`). `release.yml` runs it on every `v*` tag after signing and keeps the artifact `winget-manifest` (90 days). `packaging/winget/README.md` has the manual commands.
- **Kim's steps:** release a tag (section 5), download the artifact, `winget validate --manifest <dir>`, optionally `winget settings --enable LocalManifestFiles` and `winget install --manifest <dir>`, then fork <https://github.com/microsoft/winget-pkgs>, copy `manifests/...` into the fork, push a branch and open the pull request (or `wingetcreate submit`). An automated pipeline installs it and scans it, a moderator then merges; it is free. [Submit](https://learn.microsoft.com/en-us/windows/package-manager/package/repository)
- **Caveats:** the exe replaces itself on update, so after a self-update winget's recorded hash no longer matches the file (portable uninstall then needs `--force`); the license field is `Freeware` for now (the repo is private: decide the license text before the PR); unsigned portable exes from new publishers are more often held by the pipeline's malware scan, which signing (1.2) helps. Later versions can be automated with `wingetcreate update kiiwoom8.Aimon --version X --urls <url> --submit` and a token; not set up.

## 5. Releasing

Windows: bump `version.h`, push `master` (rolling `latest` for the self-update, unchanged) and, for winget and the Store, push a tag `vX.Y.Z` (also publishes the tagged release, the mirror and the winget artifact). The Store MSIX is built on every run when its variables exist; submit the one of the tagged run. Android: every push touching `android/**` builds, tests, signs, publishes the GitHub APK and builds the Play bundle.

## 6. Public status page and alerts

`web/static/status.html` is served at `https://aimon-132-145-120-208.sslip.io/status.html` (no sign-in, no account data; the browser itself asks the web host, `/relay/ping`, the API's `hello` and `/status.json`). `server-monitor/` is a separate Apps Script project (not the API: `UrlFetchApp`, `MailApp` and `ScriptApp` need OAuth scopes the deployed API must not gain) whose time trigger probes the same things every 5 minutes and **emails the admin on a state change only**, at most one mail per 30 minutes and 12 a day. Details and setup: docs/SERVER.md "Status page and alerts". The ops worker's backup and health-check commits were **not on `master` yet** when this was written, so the backup row reads a file they should write (`/var/www/aimon/status.json`, format in docs/SERVER.md) and shows "unknown" until it exists; no alert fires for an unknown.

## 7. Open items before the public launch

| Item | Where |
|---|---|
| Android target API 36 migration | 3.3: blocks Play |
| `StartupTask.RequestEnableAsync` in the Store build | 2 |
| Run the MSIX on a PC with a test certificate before submitting | 2 |
| Screenshots, test Google account, two Play permission videos | 3.7 |
| Ops worker: write `status.json`; then rebase `server-monitor` probes onto their health endpoint | 6 |
| License text for winget | 4 |

## 8. Files

`.github/workflows/release.yml`, `.github/workflows/android.yml`, `packaging/msix/`, `packaging/winget/`, `packaging/store/` (`listing.ko.md`, `listing.en.md`, `privacy-answers.md`), `tools/winget_manifest.py`, `tools/check_store_build.py`, `tools/monitor_test.mjs`, `server-monitor/`, `web/static/status.html`, `android/app/src/play/AndroidManifest.xml`.

## 9. Kim's steps in order

1. Microsoft Store developer account, free: <https://storedeveloper.microsoft.com> (ID + selfie). Create the app, reserve 아이몬/Aimon, copy Product identity into the repository variables `STORE_IDENTITY_NAME`, `STORE_PUBLISHER`, `STORE_PUBLISHER_DISPLAY`; upload the `aimon-store-msix` artifact; fill in `packaging/store/`. Free.
2. Google Play Console account, **$25** once; make the upload key (3.4) and the three `PLAY_UPLOAD_*` secrets; recruit 12 testers now so the 14 days run while the code blocker (3.3, target API 36) is done; closed test; apply for production.
3. (Optional now, useful for GitHub downloads and winget) SSL.com IV certificate **$129 a year** + eSigner plan; add the four `ES_*` secrets and the variable `ESIGNER` = `1`. Or, with an eligible organization, Azure Artifact Signing **$9.99 a month** and the Azure secrets/variables.
4. winget: after a `v*` tag, validate the `winget-manifest` artifact and open the PR to `microsoft/winget-pkgs`. Free.
5. Status and alerts: create the `server-monitor` Apps Script project, `clasp push`, run `setupMonitor` once and approve the mail/trigger scopes (docs/SERVER.md); then `tools/deploy_web.sh` publishes the status page. Free.

## 10. Landing page, browser extension and macOS (2026-12-04)

Three more ways in. What CI does is marked **CI**; what only the owner can do (accounts, money, recording) is marked **Kim**.

### 10.1 Landing page `/welcome/`

- **Source and build (CI/deploy):** `web/welcome/template.html` + `web/welcome/strings.json` (ko, en, ja; the build fails when a language lacks a key) are rendered by `tools/build_web.py` into `welcome/index.html` (Korean), `welcome/en.html`, `welcome/ja.html` and published by `tools/deploy_web.sh` like the privacy pages (which also checks `https://.../welcome/` answers). Caddy serves the folder from `/var/www/aimon` (`/welcome` redirects to `/welcome/`); the page picks the language like the privacy pages (`?hl=`, the web page's choice, the browser's language). It is one small file per language (about 10 KB), no framework; its pictures are the public mirror's (`kiiwoom8/aimon-releases`, `species/.../hubs/sit@4x.png` and `reference@4x.png`).
- **Buttons:** Windows `Aimon.exe` and Android `Aimon.apk` from the public mirror, plus links to the extension and the macOS zip. There is no winget, Microsoft Store or Google Play button because none of them exists yet (sections 2 to 4): when a listing goes live, add its button to `template.html` (and the label to `strings.json`).
- **Demo video (Kim):** record 15 seconds with Aimon's 화면 녹화 module (the pet walking, a summon between PC and phone), export it as H.264 MP4 under about 10 MB, then `scp -i ~/.ssh/me_usage_oci demo.mp4 ubuntu@132.145.120.208:/var/www/aimon/welcome/demo.mp4`. The page asks for `/welcome/demo.mp4` (a HEAD request) and shows the video section only when the file exists; a deploy never deletes it.

### 10.2 Chrome / Edge extension

- **CI** (`.github/workflows/extension.yml`): emscripten builds `tailmon_core.c` to `aimon_core.wasm`, `extension/test/extension_test.mjs` runs (the manifest is minimal, the three locales are complete, every script parses, the pack download rule with a fake mirror, and the real core stepping over Nyamo, Dambi's egg and Damkong), then `Aimon-extension.zip` is the artifact and, on master, is attached to the `latest` release and the public mirror.
- **Kim:** the store steps, texts and permission justifications are in `extension/STORE.md` (Chrome Web Store developer account, **US$5** once; Edge Add-ons is free). Until it is listed, load the unzipped folder with *Load unpacked*. The privacy policy needs no change for the extension: it keeps only the Aimon session token (the same one the web page holds) in its own storage and calls the same API.

### 10.3 macOS

- **CI** (`.github/workflows/macos.yml`, `macos-latest`): `make -C macos test` (a real pack loaded in the core, stepped for simulated minutes, painted, saved, teleported; the presence rules), `make -C macos zip` (universal arm64 + x86_64, ad-hoc signed `Aimon.app` inside `Aimon-mac.zip`), then on master the `latest` release and the public mirror.
- **Unsigned for now:** a downloaded app that is not notarized is blocked by Gatekeeper. The first time: right-click `Aimon.app` -> *Open* -> *Open* (or `xattr -dr com.apple.quarantine Aimon.app`). The README says so.
- **Notarization (Kim, Apple Developer Program, US$99 a year):** enroll at <https://developer.apple.com/programs/> (an individual may do it with an Apple ID and ID check); in *Certificates* create a **Developer ID Application** certificate and export it with its private key as `.p12`; make an app-specific password for the Apple ID (or an App Store Connect API key). Add repository secrets `MACOS_CERT_P12` (base64 of the file), `MACOS_CERT_PASSWORD`, `APPLE_ID`, `APPLE_TEAM_ID`, `APPLE_APP_PASSWORD`. Then the build job needs these steps (not written yet, they need the account): import the certificate into a temporary keychain, `codesign --force --deep --options runtime --timestamp --sign "Developer ID Application: ..." Aimon.app`, `ditto -c -k --keepParent Aimon.app Aimon-mac.zip`, `xcrun notarytool submit Aimon-mac.zip --apple-id ... --team-id ... --password ... --wait`, `xcrun stapler staple Aimon.app`, zip again. The app needs no entitlements (it only uses the network and its own window).
- **Not verified without a Mac:** the Objective-C app (`macos/*.m`) was written without a compiler for it; the portable parts (core, presence rules) have the headless test. The first CI run on `macos-latest` is its first compile; expect a round of fixes, and a manual run on a real Mac (summon, teleport, sleep, two screens) before announcing it.
