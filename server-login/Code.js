/* Aimon sign-in (kiiwoom8/aimon, docs/SERVER.md "Google sign-in").
 *
 * A second, tiny Apps Script web app that runs as the Google user who opens it. It does one thing: it reads that
 * user's Google address and signs it for the Aimon server, so the device that opened this page can join the
 * account of that address. The Aimon server itself runs anonymously (devices call it without a Google session), so
 * it cannot see who is signed in; this page can, and it proves it with HMAC-SHA256 over nonce, address and time
 * under a secret both projects share (secret.js, made by tools/deploy_server.sh, never in git).
 *
 * The page asks before it links: a link someone else sent would otherwise put their device into your account.
 * With ?w=1 it signs "web \n address \n time" instead and links to the Aimon web page (server/web.html), which turns
 * that into a web session for the account of this address.
 * Scope: userinfo.email only (appsscript.json).
 */

var AIMON_API = 'https://script.google.com/macros/s/AKfycbzxI1pt8vj1QUu3Myk-oUlqfne5m7gugq9moTC_I_nXE1gGliHpuP9QF4lKvWrL-aa0ow/exec';
// the web page on its own host (server/Code.js A.WEB_PAGE, web/): ?w=1 sends the signed address there
var AIMON_PAGE = 'https://aimon-132-145-120-208.sslip.io/';

function hex_(bytes) {
  return bytes.map(function (b) { return ('0' + (b & 255).toString(16)).slice(-2); }).join('');
}

function esc_(s) {
  return String(s).replace(/[&<>"']/g, function (c) { return { '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]; });
}

function doGet(e) {
  var p = (e && e.parameter) || {};
  var nonce = String(p.n || '');
  var kind = p.k === 'android' ? '폰' : 'PC';
  var name = String(p.d || '').replace(/[\u0000-\u001f\u007f]/g, ' ').slice(0, 60);
  var email = String(Session.getActiveUser().getEmail() || '').trim().toLowerCase();
  var body;
  if (p.w && email) {   // the web page's sign-in: the signed address goes back to the page in its fragment
    var wts = String(Date.now());
    var wsig = hex_(Utilities.computeHmacSha256Signature('web\n' + email + '\n' + wts, LOGIN_SECRET));
    var page = AIMON_PAGE + '#g=' + encodeURIComponent(email) + '&ts=' + wts + '&s=' + wsig;
    body = '<h1>아이몬</h1><p class="who">' + esc_(email) + '</p><p>이 계정의 아이몬 상태 페이지로 들어가요.</p>' +
      '<a href="' + esc_(page) + '" target="_top"><button>아이몬 열기</button></a>';
  } else if (p.w) {
    body = '<h1>아이몬</h1><p>Google 계정 주소를 읽지 못했어요. 브라우저에서 Google에 로그인한 뒤 다시 여세요.</p>';
  } else if (!/^[0-9a-f]{64}$/.test(nonce)) {
    body = '<h1>아이몬</h1><p>이 주소는 아이몬 앱에서 "Google 계정으로 로그인"을 눌러야 열려요.</p>';
  } else if (!email) {
    body = '<h1>아이몬</h1><p>Google 계정 주소를 읽지 못했어요. 브라우저에서 Google에 로그인한 뒤 다시 여세요.</p>';
  } else {
    var ts = String(Date.now());
    var sig = hex_(Utilities.computeHmacSha256Signature(nonce + '\n' + email + '\n' + ts, LOGIN_SECRET));
    var args = { n: nonce, e: email, ts: ts, s: sig };
    var link = AIMON_API + '?ln=' + nonce + '&e=' + encodeURIComponent(email) + '&ts=' + ts + '&s=' + sig;
    body =
      '<h1>아이몬 로그인</h1>' +
      '<p class="who">' + esc_(email) + '</p>' +
      '<p>' + esc_(kind) + (name ? ' <b>' + esc_(name) + '</b>' : '') + '을(를) 이 Google 계정의 아이몬에 연결해요. ' +
      '펫, 경험치, 바로가기가 이 계정에 저장되고 같은 계정의 PC와 폰이 함께 써요. 아이몬은 Google 계정으로만 써요.</p>' +
      '<p class="warn">방금 아이몬에서 직접 로그인을 누른 게 아니라면 연결하지 마세요.</p>' +
      '<button id="go">연결</button> <a id="alt" href="' + esc_(link) + '" target="_top">버튼이 안 되면 여기</a>' +
      '<p id="msg"></p>' +
      '<script>var A=' + JSON.stringify(AIMON_API) + ',X=' + JSON.stringify(args) + ';' +
      'document.getElementById("go").onclick=function(){var b=this,m=document.getElementById("msg");b.disabled=true;m.textContent="연결하는 중...";' +
      'fetch(A,{method:"POST",body:JSON.stringify({fn:"loginDone",args:[X.n,X.e,X.ts,X.s]})}).then(function(r){return r.json();})' +
      '.then(function(o){if(o.ok){m.textContent="로그인됐어요. 이 창을 닫고 아이몬으로 돌아가세요.";b.style.display="none";document.getElementById("alt").style.display="none";}' +
      'else{m.textContent="실패: "+o.error;b.disabled=false;}})' +
      '.catch(function(){m.textContent="연결하지 못했어요. 아래 링크를 누르세요.";b.disabled=false;});};</script>';
  }
  var html = '<!doctype html><html><head><meta charset="utf-8"><style>' +
    'body{font:16px/1.5 system-ui,sans-serif;max-width:520px;margin:40px auto;padding:0 16px;color:#222}' +
    'h1{font-size:22px}.who{font-weight:600;font-size:18px}.warn{color:#a33;font-size:14px}' +
    'button{font-size:18px;padding:10px 28px;border-radius:8px;border:0;background:#1a73e8;color:#fff;cursor:pointer}' +
    'button:disabled{opacity:.5}#alt{font-size:13px;margin-left:12px;color:#666}#msg{margin-top:16px}' +
    '.legal{margin-top:28px;font-size:13px}.legal a{color:#666}' +
    '</style></head><body>' + body +
    '<p class="legal"><a href="' + esc_(AIMON_PAGE + 'privacy.html') + '" target="_blank" rel="noopener">개인정보 처리방침</a></p></body></html>';
  return HtmlService.createHtmlOutput(html).setTitle('아이몬 로그인')
    .addMetaTag('viewport', 'width=device-width, initial-scale=1');
}
