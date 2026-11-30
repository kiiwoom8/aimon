# Aimon for Android

Install [Aimon.apk](https://github.com/kiiwoom8/aimon/releases/download/android-latest/Aimon.apk) on Android 10 or later. Open **Aimon → 다른 앱 위에 펫 표시** and grant the overlay permission. The notification offers **PC로 보내기**, **폰으로 부르기** and **끄기**.

The app has two tabs. **펫**: the overlay switch, 바로가기, the version and **업데이트 확인**. **계정**: the account on the Aimon server (Google address, Tailmon EXP, every linked device with when it was last seen), **Google 계정으로 로그인** / switch, **새로고침**, and the six-digit codes.

Sign in with **Google 계정으로 로그인** (the browser opens Aimon's sign-in page; press **연결**) with the same Google account as the PC: the pet, her exp and the 바로가기 are the account's, and she shows on one device at a time. The notification shows where she is and her EXP (1 per minute on a lit screen). The pet is 150 dp tall (96 dp before 2026-11-30).

Without sign-in, open **기기 연결** in the Aimon Windows tray to bring over the PC's shortcuts. Enter its six digits under **다른 기기의 코드 입력** on the phone. A code expires after ten minutes and works once. A phone can also show a code for another device to join it.

Tap Tailmon for the PC's bubble beside her (`PetBubble.java`, drawn like `secretary.c` `draw_bubble` with the PC's 96-dpi pixels as dp): the **바로가기** title, one numbered row per shortcut, then two buttons to a row: **바로가기 편집** (all nine slots, name and target; saved to the account only if no device changed them since they were read, `put` with `baseSeq`), **이동 멈춤** / **자유 이동** (per phone, like the PC's `[secretary] roam`; on by default), **제자리로** (back to where she was last put down), **PC로 보내기** (while this phone holds her and the account has a PC, as the PC shows 폰으로 보내기) and **Aimon 계정** (opens the 계정 tab). A tap outside or on her closes it. An HTTP(S) shortcut opens in the browser; the desktop Claude shortcut opens claude.ai; PC-only targets (programs, folders) are not listed. The PC's **이 페이지 추가** is Share → **Aimon 바로가기에 추가** on the phone: the page goes into the first empty slot with its title. **다음 화면** needs a second monitor and the keyboard footer a keyboard, so the phone has neither. Hold or drag to carry her, and release to put her down.

**Rule (Kim, 2026-11-30): every PC option of the pet (bubble items, pet tray items, their labels and look) has its phone counterpart in the same change.** "always sync options of pc to app including ui, 위치고정, pc 로 내보내기 etc". A PC-only item says why in `PetBubble.java`'s header. The phone caches the last shortcuts for offline use. If upgrading from the z overlay, turn that overlay off in z or update z. Android keeps each app's identity and permissions separately.

## Updates

Aimon updates itself (`Updater.java`; owner rule 2026-11-30: every APK auto-updates). CI publishes `version.json` (`versionCode`, `sha256`, `size`) next to `Aimon.apk` on the public `android-latest` release. The service looks once an hour and downloads at most every 6 hours; the 펫 tab's **업데이트 확인** looks now. A newer build is checked (SHA-256, package name, version) and handed to Android's PackageInstaller. The first update asks once, by notification, to allow "install unknown apps" for Aimon and shows Android's confirmation; after that Aimon is the installer of record and on Android 12+ updates install without a dialog. Builds before 1.10 have no updater: install 1.10 or later once by hand.

## Build and release

The Gradle project under `android/` compiles the same root C files as the desktop program. It packages `assets/tailmon/motion-z.bin` from that checkout as an uncompressed asset. Build with JDK 17, Gradle 8.9 and Android SDK 34. Run `gradle assembleDebug connectedDebugAndroidTest` from the Android directory with a connected test device.

CI runs an Android 14 x86_64 emulator. Disposable devices exercise the pairing screen, pet overlay, browser shortcut and return to PC against the live server. The workflow verifies all three native libraries and the motion pack inside the signed APK before publication. Android releases have a versioned tag and the fixed download above. Release signing uses Aimon's own PKCS12 key in GitHub Actions secrets. The Windows updater uses the separate Windows latest release.
