# Privacy answers for the store forms

What Aimon's server stores is in `docs/SERVER.md` (accounts, documents, shop, presence, relay); this page turns it into the answers Google Play's Data safety form and the Microsoft Store submission ask for. If the server stores something new, change both.

**Privacy policy URL:** <https://aimon-132-145-120-208.sslip.io/privacy.html> (`web/privacy.html`, Korean; linked from the web page, which the phone app shows inside itself). Both stores take it in the listing.

**Account deletion:** in the app and on the web: 설정 -> 계정 -> 계정 삭제 (the phone app shows the web page inside itself, so this is the in-app path), web link <https://aimon-132-145-120-208.sslip.io/> (sign in, then the same place). It removes the account and its documents (`deleteAccount`, docs/SERVER.md "Operations"); backups of it rotate out within 8 weeks, as the privacy page says. 내 데이터 받기 beside it exports the data.

## What the server stores, per account

| Data | Where it comes from | Why | Shared |
|---|---|---|---|
| Google account email (lower-cased; its SHA-256 is the lookup key) | Google sign-in on the sign-in page | one account per Google address; admin check | no |
| Device ids (`pc:<hex>`, `android:<hex>`, made by the server), device names (the PC's or phone's name), last-seen time | the device | list "내 기기", send her to a device | no |
| Pet state: exp, level, stats, Aimons (line, name the player gave), presence (which device shows her) | the app | the pet itself | no |
| 바로가기 slots (label + web address / program / folder path, 30 at most) | the player | sync the bubble between PC and phone | no |
| Pet and module settings (`pet`, `modules`) | the player | sync settings | no |
| Coins, ledger (30 last entries), inventory, PvP rating and record | the server | the shop and PvP | no |
| Web session tokens (only their SHA-256), relay channel secret | the server | stay signed in on the web page, fast device switching | no |

Not collected: location, contacts, photos or files, messages, calls, health, financial data, advertising ID, browsing history, keystrokes, screen contents, recordings, microphone audio, crash or analytics data (Aimon has no analytics SDK and no ads).

On the device only: keystrokes (the Vim module and text shortcuts read them locally through a Windows keyboard hook), UI Automation element names (click hints), screen recordings (an MP4 file on the device: Movies/Aimon on the phone), microphone sound (only while a recording with sound runs).

## Google Play, Data safety form

- Does the app collect or share user data: **collects, does not share** (Google Apps Script and the Oracle VM that host the server are service providers acting for Aimon; Google Play does not count that as sharing).
- Data types collected:
  - Personal info > **Email address**: required, purpose **Account management** and **App functionality**.
  - Personal info > **User IDs**: the server-made device and account ids; required, **App functionality**.
  - App activity > **Other user-generated content**: the 바로가기 (labels and addresses); optional, **App functionality**.
  - App activity > **App interactions**: exp, level, PvP record, purchases of in-game coins; required, **App functionality**.
  - Device or other IDs: the server-made device id only (no advertising ID, no Android ID); required, **App functionality**.
  - Everything else: not collected. Audio, video and screen content stay on the phone and are not collected.
- Is all data encrypted in transit: **yes** (HTTPS to Apps Script and to `aimon-132-145-120-208.sslip.io`).
- Can users request deletion: **yes**, once the account deletion above exists (state the in-app path and the web link). Until then do not answer yes.
- Not a children's app: target audience 13+ (a Google account is needed).
- Ads: none. In-app purchases: none today (paid coins are off, `PAID_ON` false, docs/SERVER.md "Paid coins"); if paid coins open, answer again and use Google Play Billing in the Play build (digital goods bought in a Play app must use it).
- Permissions declarations (Play Console > App content):
  - `SYSTEM_ALERT_WINDOW` is a special permission the user grants in Android's own screen (the app sends them there once; docs/ANDROID.md); there is no declaration form for it, but the review checks that the overlay is the core feature and the user can turn it off (it is: 설정 > 이 폰 > 다른 앱 위에 펫 표시).
  - Foreground service `specialUse` (the pet drawn over other apps; the manifest property text is the review text) and `mediaProjection` (screen recording started by the user): each needs a description, the user impact if it is stopped, and a short video of the feature (record these two videos on a phone).
  - `RECORD_AUDIO` (runtime permission, only for a recording with sound), `POST_NOTIFICATIONS`, `RECEIVE_BOOT_COMPLETED`.
  - `REQUEST_INSTALL_PACKAGES` and `UPDATE_PACKAGES_WITHOUT_USER_ACTION` are removed in the Play build: no declaration.
  - No `AccessibilityService`: Aimon's Android app has none, so no accessibility declaration.

## Microsoft Store

- Privacy policy URL: required (the app uses the internet and a keyboard hook); same page as above.
- Capabilities shown in the listing: `runFullTrust` (a packaged desktop app), Internet.
- Certification notes (Partner Center, "Notes for certification"): say that Aimon needs a Google account to show the pet (give a test Google account's sign-in as the Store allows: the test account must not hold anything private); that the Vim module reads keystrokes locally through a low-level keyboard hook to turn keys into mouse moves, with no network use of keystrokes; that the 키보드 잠금 module only acts on its hotkey (Ctrl+Alt+L) and ignores keys while the user has locked them; that the app never updates itself in the Store build.
