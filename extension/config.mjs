// config.mjs - the addresses the extension talks to. They are the ones the web page and the apps use
// (server/Code.js A.WEB_URL / A.WEB_PAGE, common.h AIMON_RELEASE_BASES); extension/test/config_test.mjs fails CI when
// they drift apart.
export const API = 'https://script.google.com/macros/s/AKfycbzxI1pt8vj1QUu3Myk-oUlqfne5m7gugq9moTC_I_nXE1gGliHpuP9QF4lKvWrL-aa0ow/exec';
export const PAGE = 'https://aimon-132-145-120-208.sslip.io/';
// species packs and pictures: the public mirror first, then kiiwoom8/aimon (the same order as the PC and the phone)
export const RELEASE_BASES = [
  'https://github.com/kiiwoom8/aimon-releases/releases/latest/download/',
  'https://github.com/kiiwoom8/aimon/releases/latest/download/'
];
export const PICTURE_BASE = 'https://raw.githubusercontent.com/kiiwoom8/aimon-releases/main/species/';
// the web page keeps its session here (server/web.html KEY); the extension reads it only from PAGE's own tab
export const PAGE_TOKEN_KEY = 'aimonWebToken';
export const TOKEN_RE = /^ws1\.[0-9a-f]{64}$/;
