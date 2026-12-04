# Chrome Web Store listing and the owner's steps

The extension is `extension/` (Manifest V3, Chrome and Edge). CI (`.github/workflows/extension.yml`) builds the pet core to
WebAssembly, tests it and publishes `Aimon-extension.zip` (the artifact `aimon-extension`, and on master the `latest`
release and its public mirror). That zip is exactly what the store takes (`manifest.json` at its root).

## The owner's steps (accounts, money, review)

1. **Chrome Web Store developer account**: <https://chrome.google.com/webstore/devconsole>, one-time registration fee **US$5**
   (a Google account, a card; the fee is paid once for all items). Turn on 2-step verification first. Individual accounts
   may need to verify an email and, for some countries, a contact address.
2. **New item** -> upload `Aimon-extension.zip` (download it from the latest release: `.../releases/latest/download/Aimon-extension.zip`).
3. **Store listing** tab: paste the texts below (name, short description, detailed description) in Korean (default), English and
   Japanese; category *Productivity*; upload the icon `icons/icon-128.png` and 1 to 5 screenshots (1280x800 or 640x400) of the popup
   with the pet, taken by the owner (never drawn: screenshots of the real popup only); language: Korean.
4. **Privacy** tab: paste the *single purpose* and the *permission justifications* below; *data usage*: tick *Authentication
   information* (the Aimon sign-in token, kept in the extension's private storage) and nothing else; certify the three limited-use
   statements (no selling, no unrelated use, no creditworthiness use); *privacy policy URL*:
   `https://aimon-132-145-120-208.sslip.io/privacy.html`. *Remote code*: **No** (the WebAssembly core ships inside the package;
   nothing is evaluated from the network).
5. **Distribution**: public, all regions (or unlisted first); submit for review (usually a few days; extensions with host
   permissions can take longer). Each update: raise `"version"` in `extension/manifest.json`, push, upload the new zip.
6. **Edge** (optional, free): <https://partner.microsoft.com/dashboard/microsoftedge> -> *Edge Add-ons* -> upload the same zip; the
   listing texts are the same.
7. Until the store listing exists, people can install the zip by hand: unzip, `chrome://extensions` (or `edge://extensions`),
   *Developer mode*, *Load unpacked*, choose the folder.

## Single purpose

Show the user's Aimon (a cyber pet) in the toolbar popup and summon her to one of the user's own devices.

## Permission justifications

- `storage`: keeps the Aimon sign-in token and a copy of the pet pack index in the extension's private storage.
- `scripting`, with the host permission for `aimon-132-145-120-208.sslip.io`: after the user clicks 로그인 the extension opens the
  Aimon web page; once the page has signed in, the extension reads the page's own session token from that page's local storage
  (one fixed key, `aimonWebToken`) so the popup can call the Aimon server. It runs only on that one host, never on any other site,
  and only while a sign-in the user started is pending. There are no content scripts.
- `https://script.google.com/macros/s/*` and `https://script.googleusercontent.com/*`: the Aimon server (a Google Apps Script web
  app) answers the popup's calls (the pet's name, level, EXP, the devices, summon).
- `https://aimon-132-145-120-208.sslip.io/*`: the Aimon web page and its relay (the fast lane that tells the devices about a summon).
- `https://github.com/kiiwoom8/*`, `https://objects.githubusercontent.com/*`, `https://release-assets.githubusercontent.com/*`:
  downloading the pet's animation pack (8 to 18 MB, checked against a SHA-256 list, cached once) from the public release
  mirror `kiiwoom8/aimon-releases`.

## Korean (default)

**Name**: 아이몬 (Aimon)

**Short description** (132 characters at most): 내 PC와 폰에 사는 사이버 펫 아이몬을 브라우저 툴바에서 보고, 원하는 기기로 소환해요.

**Detailed description**:

아이몬은 내 PC와 폰에 살면서 기기 사이를 순간이동하는 사이버 펫이에요. 이 확장 프로그램은 툴바에서 아이몬을 보여 줘요.

- 지금 내 계정에서 쓰는 아이몬이 움직이는 모습으로 나타나요. 이름, 레벨, EXP도 함께 보여 줘요.
- 소환 버튼으로 아이몬을 내 PC나 폰 중 원하는 기기로 불러와요.
- 메뉴 버튼은 아이몬 웹 페이지(레벨, 상점, 모듈, 설정)를 열어요.
- 로그인은 아이몬 웹 페이지의 Google 로그인을 그대로 써요. 비밀번호는 아이몬에 오지 않아요.

아이몬은 Windows와 Android 앱이 있고, 같은 Google 계정으로 로그인해야 해요. 광고, 분석, 외부 추적 도구는 없어요. 이 확장 프로그램은 다른 웹사이트의 내용을 읽거나 바꾸지 않아요.

## English

**Name**: Aimon

**Short description**: See Aimon, the cyber pet that lives on your PC and phone, in the toolbar and summon her to any of your devices.

**Detailed description**:

Aimon is a cyber pet that lives on your PC and phone and teleports between them. This extension shows her in your toolbar.

- Your account's active Aimon appears animated, with her name, level and EXP.
- The Summon button brings her to the PC or phone you choose.
- The Menu button opens the Aimon web page (level, shop, modules, settings).
- Sign-in uses the Aimon web page's own Google sign-in. Your Google password never reaches Aimon.

Aimon also has Windows and Android apps and needs the same Google account everywhere. There are no ads, analytics or outside tracking tools. This extension does not read or change any other website.

## Japanese

**Name**: アイモン (Aimon)

**Short description**: PCとスマホに住むサイバーペットのアイモンをツールバーで見て、好きな端末に召喚できます。

**Detailed description**:

アイモンは、あなたのPCとスマホに住み、端末の間をテレポートするサイバーペットです。この拡張機能は、ツールバーにアイモンを表示します。

- アカウントで使っているアイモンが、名前、レベル、EXPと一緒に動く姿で表示されます。
- 召喚ボタンで、アイモンを好きなPCやスマホに呼べます。
- メニューボタンで、アイモンのWebページ(レベル、ショップ、モジュール、設定)を開きます。
- ログインは、アイモンのWebページのGoogleログインをそのまま使います。Googleのパスワードがアイモンに届くことはありません。

アイモンにはWindowsとAndroidのアプリもあり、どこでも同じGoogleアカウントでログインします。広告、分析、外部の追跡ツールはありません。この拡張機能は、他のWebサイトの内容を読んだり変えたりしません。

## Notes

- The popup draws the pet by running `tailmon_core.c` as WebAssembly (`wasm/`); the pack comes from the public mirror like the phone's.
  Forms without an animation pack (for example an egg of a line that has none) show their still picture.
- Sign-out in the popup removes the extension's copy of the token only. The web page keeps its own session until its own
  *로그아웃* (the two share one token, so signing out on the page also signs the popup out at its next refresh).
- The store listing is private data of the project: no account, key or payment detail is stored in this repository.
