# Aimon for Android

Install [Aimon.apk](https://github.com/kiiwoom8/aimon/releases/download/android-latest/Aimon.apk) on Android 10 or later. Open **Aimon → 다른 앱 위에 펫 표시** and grant the overlay permission. The notification offers **PC로 보내기**, **폰으로 부르기** and **끄기**.

To bring over the PC's shortcuts, open **기기 연결** in the Aimon Windows tray. Enter its six digits under **다른 기기의 코드 입력** on the phone. A code expires after ten minutes and works once. A phone can also show a code for another device to join it.

Tap Tailmon for the account's nine 바로가기. An HTTP(S) shortcut opens in the browser. The desktop Claude shortcut opens claude.ai. Hold or drag to carry her, and release to put her down. The phone caches the last shortcuts for offline use. If upgrading from the z overlay, turn that overlay off in z or update z. Android keeps each app's identity and permissions separately.

## Build and release

The Gradle project under `android/` compiles the same root C files as the desktop program. It packages `assets/tailmon/motion-z.bin` from that checkout as an uncompressed asset. Build with JDK 17, Gradle 8.9 and Android SDK 34. Run `gradle assembleDebug connectedDebugAndroidTest` from the Android directory with a connected test device.

CI runs an Android 14 x86_64 emulator. Disposable devices exercise the pairing screen, pet overlay, browser shortcut and return to PC against the live server. The workflow verifies all three native libraries and the motion pack inside the signed APK before publication. Android releases have a versioned tag and the fixed download above. Release signing uses Aimon's own PKCS12 key in GitHub Actions secrets. The Windows updater uses the separate Windows latest release.
