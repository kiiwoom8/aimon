/* Aimon server texts in Korean, English and Japanese (docs/I18N.md).
 *
 * Korean is the source and the default. The language of a request is the account's `lang` pet setting (ko, en, ja), else
 * the client's own hint (`l` in a device call, the page's language in a web call), else Korean. setLang_ sets it for the
 * rest of the request; T_ gives a text of the table in that language. Error texts keep their `kind: ` prefix: throw sites
 * write the Korean text as before and errText_ (Code.js) translates it by matching it against the Korean templates here
 * ({name} marks a part that changes), so a Korean client sees the very same bytes as before.
 * One row = [id, ko, en, ja]. tools/i18n_test.mjs checks that the three languages have the same keys and placeholders
 * and that every Korean text in a throw site of server/*.js has a template.
 * The sign-in page, the admin-only texts and the monitor mail stay Korean on purpose (docs/I18N.md "Not translated"). */

var LANGS_ = ['ko', 'en', 'ja'];
var LANG_NOW_ = 'ko';

function langOk_(l) { return l === 'ko' || l === 'en' || l === 'ja'; }

/* sets the language of this request: the account's choice first, then the client's hint */
function setLang_(aid, hint) {
  var l = '';
  try {
    if (aid) {
      var d = read_(docKey_(aid, 'pet'));
      l = d && d.value && typeof d.value === 'object' ? String(d.value.lang || '') : '';
    }
  } catch (e) { l = ''; }
  if (!langOk_(l)) l = langOk_(String(hint || '')) ? String(hint) : 'ko';
  LANG_NOW_ = l;
  return l;
}

var MSG_ROWS_ = [
  /* ---- errors and notices of Code.js ---- */
  ['e.nameLen', '이름은 1~12자로 지어 주세요', 'Names are 1 to 12 characters long', '名前は1〜12文字にしてください'],
  ['e.noPet', '그런 아이몬이 없어요', 'There is no such Aimon', 'そのアイモンはいません'],
  ['e.needTicket', '이름을 바꾸려면 상점의 이름 변경권이 필요해요', 'Renaming needs a Name Change Ticket from the shop', '名前を変えるにはショップの名前変更券が必要です'],
  ['e.adminDo', '관리자만 할 수 있어요', 'Only the admin can do this', '管理者だけができます'],
  ['e.adminSee', '관리자만 볼 수 있어요', 'Only the admin can see this', '管理者だけが見られます'],
  ['e.notForm', '이 아이몬의 모습이 아니에요', 'That is not a form of this Aimon', 'このアイモンの姿ではありません'],
  ['e.noLine', '그런 아이몬 계열이 없어요', 'There is no such Aimon line', 'そのアイモンの系統はありません'],
  ['e.notLineForm', '그 계열의 모습이 아니에요', 'That is not a form of this line', 'その系統の姿ではありません'],
  ['e.aimonMax', '아이몬은 최대 {n}마리까지 키울 수 있어요', 'You can raise up to {n} Aimons', 'アイモンは最大{n}匹まで育てられます'],
  ['e.ledger', '코인 기록이 이어지지 않아 저장하지 않았어요', 'The coin record did not line up, so nothing was saved', 'コインの記録がつながらないため、保存しませんでした'],
  ['e.notSold', '아직 팔지 않는 상품이에요', 'This item is not on sale yet', 'まだ販売していない商品です'],
  ['e.coinsShort', '코인이 모자라요 ({price} 코인 필요, 지금 {coins} 코인)', 'Not enough coins ({price} needed, you have {coins})', 'コインが足りません（{price}コイン必要、現在{coins}コイン）'],
  ['e.noItem', '그런 상품은 없어요', 'There is no such item', 'そんな商品はありません'],
  ['e.priceChanged', '가격이 바뀌었어요 (지금 {price} 코인). 다시 확인하세요', 'The price changed (now {price} coins). Check it again', '価格が変わりました（現在{price}コイン）。もう一度確認してください'],
  ['e.paidOff', '유료 코인은 아직 열리지 않았어요', 'Paid coins are not available yet', '有料コインはまだ利用できません'],
  ['e.noStat', '그런 능력치는 없어요', 'There is no such stat', 'そのステータスはありません'],
  ['e.noPoints', '남은 포인트가 없어요', 'No points left', '残りのポイントがありません'],
  ['e.relogin', '다시 로그인하세요', 'Sign in again', 'もう一度ログインしてください'],
  ['e.slotBad', '{n}번 바로가기가 올바르지 않아요', 'Shortcut {n} is not valid', 'ショートカット{n}番が正しくありません'],
  ['e.slotShape', '{n}번 바로가기는 "이름 | 주소" 모양이어야 해요', 'Shortcut {n} must look like "name | address"', 'ショートカット{n}番は「名前 | アドレス」の形にしてください'],
  ['e.slotNoLabel', '{n}번 바로가기의 이름을 적어 주세요', 'Enter a name for shortcut {n}', 'ショートカット{n}番の名前を入力してください'],
  ['e.slotNoTarget', '{n}번 바로가기의 주소를 적어 주세요', 'Enter an address for shortcut {n}', 'ショートカット{n}番のアドレスを入力してください'],
  ['e.slotLabelLen', '{n}번 이름은 79자까지, | 없이 적어 주세요', 'The name of shortcut {n} can have up to 79 characters and no |', 'ショートカット{n}番の名前は79文字まで、|なしで入力してください'],
  ['e.slotTargetLen', '{n}번 주소는 2,047자까지예요', 'The address of shortcut {n} can have up to 2,047 characters', 'ショートカット{n}番のアドレスは2,047文字までです'],
  ['e.slotHttps', '{n}번 주소는 https:// 로 시작하는 웹 주소(또는 claude)여야 해요', 'The address of shortcut {n} must be a web address starting with https:// (or claude)', 'ショートカット{n}番のアドレスはhttps://で始まるWebアドレス（またはclaude）にしてください'],
  ['e.slotList', '바로가기 목록이 올바르지 않아요', 'The shortcut list is not valid', 'ショートカットの一覧が正しくありません'],
  ['e.slotRange', '바로가기는 1~{n}번까지예요', 'Shortcuts are numbered 1 to {n}', 'ショートカットは1〜{n}番までです'],
  ['e.slotsLong', '바로가기가 너무 길어요. 일부를 지우거나 줄여 주세요 (문서 {n}자까지)', 'The shortcuts are too long. Delete some or shorten them (documents hold up to {n} characters)', 'ショートカットが長すぎます。一部を削除するか短くしてください（ドキュメントは{n}文字まで）'],
  ['e.linkExpired', '이 링크는 만료됐어요. 아이몬 앱에서 다시 여세요', 'This link has expired. Open it again from the Aimon app', 'このリンクは期限切れです。アイモンのアプリからもう一度開いてください'],
  ['e.noAccount', '이 계정은 없어요', 'This account does not exist', 'このアカウントはありません'],
  ['e.loginUnverified', '로그인을 확인하지 못했어요. 다시 로그인하세요', 'Could not verify the sign-in. Sign in again', 'ログインを確認できませんでした。もう一度ログインしてください'],
  ['e.loginUsed', '이 로그인 링크는 이미 쓰였어요. 다시 로그인하세요', 'This sign-in link was already used. Sign in again', 'このログインリンクはすでに使われました。もう一度ログインしてください'],
  ['e.noDevice', '이 계정에 그 기기가 없어요', 'This account has no such device', 'このアカウントにそのデバイスはありません'],
  ['e.offlinePhone', '{name}이(가) 지금 꺼져 있어요. 폰 화면을 켜면 그쪽으로 와요', '{name} is off right now. She comes over when you turn on that phone\'s screen', '{name}は今オフです。スマホの画面をつけるとそちらに行きます'],
  ['e.offlinePc', '{name}이(가) 지금 꺼져 있어요. 그 PC에서 아이몬을 켜 주세요', '{name} is off right now. Start Aimon on that PC', '{name}は今オフです。そのPCでアイモンを起動してください'],
  ['e.menuGone', '지금은 그 메뉴를 쓸 수 없어요', 'That menu item is not available now', 'そのメニューは今は使えません'],
  ['e.deletePhrase', '"{phrase}"을(를) 정확히 입력하세요', 'Type "{phrase}" exactly', '「{phrase}」を正確に入力してください'],
  ['phrase.delete', '계정 삭제', 'Delete account', 'アカウント削除'],
  ['login.done', '로그인됐어요. 이 창을 닫고 아이몬으로 돌아가세요.', 'Signed in. Close this window and go back to Aimon.', 'ログインしました。このウィンドウを閉じてアイモンに戻ってください。'],
  ['login.fail', '로그인하지 못했어요: {msg}', 'Could not sign in: {msg}', 'ログインできませんでした: {msg}'],
  ['e.rateSec', '{label} 요청이 너무 잦아요. {n}초 뒤에 다시 해 주세요', 'Too many {label} requests. Try again in {n} s', '{label}のリクエストが多すぎます。{n}秒後にもう一度お試しください'],
  ['e.rateMin', '{label} 요청이 너무 잦아요. {n}분 뒤에 다시 해 주세요', 'Too many {label} requests. Try again in {n} min', '{label}のリクエストが多すぎます。{n}分後にもう一度お試しください'],

  /* ---- Pvp.js: food, battles ---- */
  ['e.eggNoFood', '알은 밥을 먹지 못해요. 부화하면 주세요', 'Eggs cannot eat. Feed her after she hatches', 'たまごはごはんを食べられません。孵化したらあげてください'],
  ['e.full', '아직 배가 불러요. {n}분 뒤에 다시 주세요', 'She is still full. Feed her again in {n} min', 'まだおなかがいっぱいです。{n}分後にまたあげてください'],
  ['e.noFood', '밥이 없어요. 상점에서 밥을 사 오세요', 'No food left. Buy some in the shop', 'ごはんがありません。ショップで買ってきてください'],
  ['e.ledgerCheck', '코인 기록을 확인하고 있어요. 지금은 코인이 오가는 일을 잠시 멈췄어요', 'Checking the coin record. Coin changes are paused for a moment', 'コインの記録を確認中です。コインの出し入れを一時停止しています'],
  ['e.battleServer', '배틀의 결과와 능력치는 서버가 정해요. 아이몬만 골라 주세요', 'The server decides battle results and stats. Just pick an Aimon', 'バトルの結果とステータスはサーバーが決めます。アイモンだけ選んでください'],
  ['e.needPartner', '파트너가 되어야 배틀할 수 있어요 (아기는 레벨 {n}에 자라요)', 'Only a Partner can battle (a Baby grows up at level {n})', 'パートナーになるとバトルできます（ベビーはレベル{n}で成長します）'],
  ['e.noBattle', '이 아이몬은 아직 배틀할 수 없어요', 'This Aimon cannot battle yet', 'このアイモンはまだバトルできません'],
  ['e.statsBad', '능력치가 올바르지 않아요', 'The stats are not valid', 'ステータスが正しくありません'],
  ['e.pointsOver', '능력치 포인트가 레벨이 준 것보다 많아요', 'More stat points than the level gives', 'ステータスポイントがレベルで得られる数を超えています'],
  ['e.recordOver', '전적이 배틀 횟수보다 많아요', 'More results than battles', '戦績がバトル回数を超えています'],
  ['e.needReq', '배틀에는 요청 번호가 필요해요 (영문·숫자 8~64자)', 'A battle needs a request id (8 to 64 letters or digits)', 'バトルにはリクエスト番号が必要です（英数字8〜64文字）'],
  ['battle.repeat', '이미 끝난 배틀이에요', 'This battle is already over', 'すでに終わったバトルです'],
  ['e.battleFast', '배틀 요청이 너무 잦아요. {n}초 뒤에 다시 해 주세요', 'Too many battle requests. Try again in {n} s', 'バトルのリクエストが多すぎます。{n}秒後にもう一度お試しください'],
  ['e.battleDay', '오늘은 배틀을 충분히 했어요 (하루 {n}번까지). 내일 다시 해요', 'Enough battles for today (up to {n} a day). Come back tomorrow', '今日はもう十分バトルしました（1日{n}回まで）。また明日'],
  ['feed.recovered', '밥을 먹고 기운을 되찾았어요! 원래 모습으로 돌아왔어요', 'She ate and got her strength back! She is back to her old form', 'ごはんを食べて元気が戻りました！元の姿に戻りました'],
  ['feed.meals', '냠냠! 밥 {n}/{m}', 'Yum! Food {n}/{m}', 'もぐもぐ！ごはん {n}/{m}'],
  ['feed.ok', '냠냠! 잘 먹었어요', 'Yum! That was good', 'もぐもぐ！おいしかった'],
  ['battle.won', '이겼어요!', 'You won!', '勝ちました！'],
  ['battle.lost', '졌어요', 'You lost', '負けました'],
  ['battle.draw', '비겼어요', 'A draw', '引き分けです'],
  ['battle.became', ' 큰 진화로 힘을 다 써서 아기로 돌아왔어요', ' The big evolution used up her strength, so she is a Baby again', ' 大進化で力を使い果たし、ベビーに戻りました'],

  /* ---- Community.js, Ops.js (modules) ---- */
  ['e.moduleId', '모듈 ID가 올바르지 않아요', 'The module ID is not valid', 'モジュールIDが正しくありません'],
  ['e.textCheck', '입력한 글자 수나 문자를 확인하세요', 'Check the length and characters of what you typed', '入力した文字数や文字を確認してください'],
  ['e.actionBad', '동작이 올바르지 않아요', 'The action is not valid', '動作が正しくありません'],
  ['e.actionKind', '동작 종류, 시간 또는 HTTPS 링크를 확인하세요', 'Check the action type, time or HTTPS link', '動作の種類、時間、またはHTTPSリンクを確認してください'],
  ['e.actionCount', '동작은 1~6개 필요해요', 'A module needs 1 to 6 actions', '動作は1〜6個必要です'],
  ['e.alias', '공개 이름은 글자, 숫자, 공백, 밑줄, 붙임표로 입력하세요', 'The public name can use letters, digits, spaces, underscores and hyphens', '公開名には文字、数字、スペース、アンダースコア、ハイフンを使えます'],
  ['e.googleLogin', 'Google 계정으로 로그인하세요', 'Sign in with a Google account', 'Googleアカウントでログインしてください'],
  ['e.versionCheck', '버전을 확인하세요', 'Check the version', 'バージョンを確認してください'],
  ['e.authorOnly', '만든 사람만 새 버전을 배포할 수 있어요', 'Only the author can publish a new version', '作成者だけが新しいバージョンを公開できます'],
  ['e.versionMoved', '버전이 바뀌었어요. 새로 고침 후 다시 시도하세요', 'The version changed. Refresh and try again', 'バージョンが変わりました。更新してからもう一度お試しください'],
  ['e.moduleMax', '배포할 수 있는 모듈 수를 초과했어요', 'You have too many published modules', '公開できるモジュール数を超えました'],
  ['e.actionLong', '동작과 설명의 길이를 줄여주세요', 'Shorten the actions and the description', '動作と説明を短くしてください'],
  ['e.storeFull', '모듈 배포 저장 공간이 가득 찼어요', 'The module storage is full', 'モジュールの保存容量がいっぱいです'],
  ['e.installVersion', '설치할 버전을 확인하세요', 'Check the version to install', 'インストールするバージョンを確認してください'],
  ['e.installMax', '설치한 모듈이 너무 많아요', 'You have too many modules installed', 'インストールしたモジュールが多すぎます'],
  ['e.latestCheck', '최신 버전을 다시 확인하세요', 'Check the latest version again', '最新バージョンをもう一度確認してください'],
  ['e.installedAction', '설치한 모듈의 동작을 다시 확인하세요', 'Check the actions of the installed module again', 'インストールしたモジュールの動作をもう一度確認してください'],
  ['e.actionRun', '이 동작을 실행할 수 없어요', 'This action cannot be run', 'この動作は実行できません'],

  /* ---- rate-limit labels (Pvp.js) ---- */
  ['rate.battle', '배틀', 'battle', 'バトル'],
  ['rate.feed', '밥 주기', 'feeding', 'ごはん'],
  ['rate.coins', '코인 확인', 'coin check', 'コイン確認'],
  ['rate.buy', '구매', 'purchase', '購入'],
  ['rate.focus', '집중', 'focus', '集中'],
  ['rate.tour', '안내', 'tour', 'ガイド'],
  ['rate.social', '친구 정보', 'friends', 'ともだち情報'],
  ['rate.socialset', '닉네임 바꾸기', 'nickname change', 'ニックネーム変更'],
  ['rate.friendinvite', '친구 초대', 'friend invite', 'ともだち招待'],
  ['rate.friendjoin', '초대 코드 입력', 'invite code', '招待コード'],
  ['rate.visit', '놀러 보내기', 'visit', 'おでかけ'],
  ['rate.wave', '손 흔들기', 'wave', '手をふる'],
  ['rate.gift', '선물', 'gift', 'プレゼント'],
  ['rate.idea', '아이디어 내기', 'idea', 'アイデア投稿'],
  ['rate.ideareport', '신고', 'report', '通報'],
  ['rate.parcel', '파일 보내기', 'sending files', 'ファイル送信'],

  /* ---- Engage.js ---- */
  ['eng.focusNone', '집중을 시작한 기록이 없어요', 'There is no focus session started', '集中を始めた記録がありません'],
  ['eng.focusEarly', '아직 집중 시간이 다 지나지 않았어요', 'The focus time is not over yet', 'まだ集中の時間が終わっていません'],
  ['eng.focusDone', '집중 {min}분을 마쳤어요', 'Finished {min} minutes of focus', '集中{min}分を終えました'],
  ['eng.focusExp', ' · 경험치 +{exp}', ' · EXP +{exp}', ' · 経験値 +{exp}'],
  ['eng.focusCap', ' · 오늘 경험치는 다 받았어요', ' · Today\'s EXP is maxed out', ' · 今日の経験値はもらい切りました'],
  ['eng.focusStreak', ' · {n}일째 이어가고 있어요', ' · {n} days in a row', ' · {n}日連続です'],
  ['eng.focusLen', '집중 시간은 15, 25, 50분 중에서 골라요', 'Choose a focus time of 15, 25 or 50 minutes', '集中時間は15分、25分、50分から選んでください'],
  ['eng.tourWhich', '알 수 없는 안내예요', 'Unknown tour', '不明なガイドです'],
  ['eng.achvTitle', '새 업적', 'New achievement', '新しい実績'],
  ['achv.hatch.name', '첫 부화', 'First hatch', '初めての孵化'],
  ['achv.hatch.desc', '알이 깨어났어요', 'An egg hatched', 'たまごが孵りました'],
  ['achv.evolve.name', '첫 진화', 'First evolution', '初めての進化'],
  ['achv.evolve.desc', '아기가 파트너로 자랐어요', 'A Baby grew into a Partner', 'ベビーがパートナーに成長しました'],
  ['achv.level5.name', 'Lv. 5', 'Lv. 5', 'Lv. 5'],
  ['achv.level5.desc', '레벨 5에 이르렀어요', 'Reached level 5', 'レベル5になりました'],
  ['achv.level10.name', 'Lv. 10', 'Lv. 10', 'Lv. 10'],
  ['achv.level10.desc', '레벨 10에 이르렀어요', 'Reached level 10', 'レベル10になりました'],
  ['achv.battle1.name', '첫 배틀', 'First battle', '初めてのバトル'],
  ['achv.battle1.desc', '처음 배틀을 했어요', 'Fought a first battle', '初めてバトルしました'],
  ['achv.win1.name', '첫 승리', 'First win', '初勝利'],
  ['achv.win1.desc', '처음 배틀에서 이겼어요', 'Won a first battle', '初めてバトルに勝ちました'],
  ['achv.battle10.name', '배틀 10번', '10 battles', 'バトル10回'],
  ['achv.battle10.desc', '배틀을 10번 했어요', 'Fought 10 battles', 'バトルを10回しました'],
  ['achv.battle50.name', '배틀 50번', '50 battles', 'バトル50回'],
  ['achv.battle50.desc', '배틀을 50번 했어요', 'Fought 50 battles', 'バトルを50回しました'],
  ['achv.meal1.name', '첫 식사', 'First meal', '初めてのごはん'],
  ['achv.meal1.desc', '처음 밥을 먹였어요', 'Fed her for the first time', '初めてごはんをあげました'],
  ['achv.meal30.name', '식사 30번', '30 meals', 'ごはん30回'],
  ['achv.meal30.desc', '밥을 30번 먹였어요', 'Fed her 30 times', 'ごはんを30回あげました'],
  ['achv.back.name', '기운을 되찾았어요', 'Back on her feet', '元気が戻りました'],
  ['achv.back.desc', '힘을 다 써서 아기가 된 뒤 원래 모습으로 돌아왔어요', 'Turned back into her old form after using up her strength and becoming a Baby', '力を使い果たしてベビーになったあと、元の姿に戻りました'],
  ['achv.focus1.name', '첫 집중', 'First focus', '初めての集中'],
  ['achv.focus1.desc', '집중 시간을 한 번 마쳤어요', 'Finished a focus session', '集中の時間を1回終えました'],
  ['achv.focus10.name', '집중 10번', '10 focus sessions', '集中10回'],
  ['achv.focus10.desc', '집중 시간을 10번 마쳤어요', 'Finished 10 focus sessions', '集中の時間を10回終えました'],
  ['achv.streak3.name', '3일 연속 집중', '3-day focus streak', '3日連続で集中'],
  ['achv.streak3.desc', '3일 연속으로 집중했어요', 'Focused 3 days in a row', '3日続けて集中しました'],
  ['achv.streak7.name', '7일 연속 집중', '7-day focus streak', '7日連続で集中'],
  ['achv.streak7.desc', '7일 연속으로 집중했어요', 'Focused 7 days in a row', '7日続けて集中しました'],
  ['achv.module.name', '첫 모듈', 'First module', '初めてのモジュール'],
  ['achv.module.desc', '일정 알림이나 날씨 기분을 켰어요', 'Turned on Agenda alerts or Weather mood', '予定の通知か天気ムードをオンにしました'],
  ['achv.shop1.name', '첫 구매', 'First purchase', '初めての購入'],
  ['achv.shop1.desc', '상점에서 처음 물건을 샀어요', 'Bought something in the shop for the first time', 'ショップで初めて買い物をしました'],
  ['achv.devices2.name', '두 기기', 'Two devices', '2つのデバイス'],
  ['achv.devices2.desc', 'PC와 폰을 한 계정으로 이었어요', 'Linked a PC and a phone to one account', 'PCとスマホを1つのアカウントでつなぎました'],

  /* ---- Social.js ---- */
  ['soc.nickNeeded', '먼저 친구들에게 보일 닉네임을 정해 주세요', 'First pick a nickname your friends will see', 'まず、ともだちに見えるニックネームを決めてください'],
  ['soc.nickBad', '닉네임은 2~12자로 지어 주세요. @와 줄바꿈은 쓸 수 없어요', 'Nicknames are 2 to 12 characters. @ and line breaks are not allowed', 'ニックネームは2〜12文字にしてください。@と改行は使えません'],
  ['soc.nickSaved', '닉네임을 바꿨어요', 'Nickname changed', 'ニックネームを変更しました'],
  ['soc.inviteLimit', '초대 코드는 한 번에 3개까지 만들 수 있어요. 쓰지 않은 코드가 만료되면 다시 만들어요', 'You can have up to 3 invite codes at a time. Make more when unused ones expire', '招待コードは同時に3個まで作れます。使っていないコードの期限が切れたら、また作れます'],
  ['soc.inviteGone', '초대 코드가 없거나 만료됐어요', 'That invite code does not exist or has expired', '招待コードがないか、期限切れです'],
  ['soc.inviteSelf', '내 초대 코드예요. 친구에게 보내 주세요', 'This is your own invite code. Send it to a friend', '自分の招待コードです。ともだちに送ってください'],
  ['soc.friendsFull', '친구는 20명까지 사귈 수 있어요', 'You can have up to 20 friends', 'ともだちは20人までです'],
  ['soc.friendsFullOther', '상대방의 친구가 가득 찼어요', 'The other person\'s friend list is full', '相手のともだちがいっぱいです'],
  ['soc.alreadyFriends', '이미 친구예요', 'You are already friends', 'もうともだちです'],
  ['soc.noFriend', '그런 친구는 없어요', 'There is no such friend', 'そのともだちはいません'],
  ['soc.blockedMax', '차단 목록이 가득 찼어요', 'The block list is full', 'ブロックリストがいっぱいです'],
  ['soc.joined', '친구가 됐어요', 'You are friends now', 'ともだちになりました'],
  ['soc.joinedNote', '님이 친구가 됐어요', ' is now your friend', 'さんがともだちになりました'],
  ['soc.visitEgg', '알은 놀러 갈 수 없어요. 부화하면 보내 주세요', 'Eggs cannot go out to play. Send her after she hatches', 'たまごは遊びに行けません。孵化したら送ってあげてください'],
  ['soc.visitDay', '오늘은 놀러 보낼 수 있는 횟수를 다 썼어요 (하루 3번)', 'No more visits left today (3 a day)', '今日はおでかけの回数を使い切りました（1日3回）'],
  ['soc.visitThere', '아직 그 친구네에서 놀고 있어요', 'She is still playing at that friend\'s place', 'まだそのともだちの家で遊んでいます'],
  ['soc.visitBusy', '친구네가 지금 북적여요. 조금 있다가 다시 보내 주세요', 'Your friend\'s place is crowded right now. Send her again a bit later', 'ともだちの家は今にぎやかです。少ししてからまた送ってください'],
  ['soc.visitSent', '놀러 보냈어요. 10분 동안 놀다 와요', 'Sent to play. She will be back after 10 minutes', '遊びに行かせました。10分ほど遊んで帰ってきます'],
  ['soc.waveNone', '이미 끝난 방문이에요', 'That visit is already over', 'もう終わったおでかけです'],
  ['soc.waveDone', '이미 인사했어요', 'You already said hi', 'もうあいさつしました'],
  ['soc.waveNote', '이(가) 손을 흔들었어요', ' waved at you', 'さんが手をふりました'],
  ['soc.giftNeedReq', '선물에는 요청 번호가 필요해요', 'A gift needs a request id', 'プレゼントにはリクエスト番号が必要です'],
  ['soc.giftCount', '밥은 한 번에 1~3개를 보낼 수 있어요', 'You can send 1 to 3 Food at a time', 'ごはんは一度に1〜3個送れます'],
  ['soc.giftDay', '오늘은 밥을 더 보낼 수 없어요 (하루 3개)', 'No more Food to send today (3 a day)', '今日はこれ以上ごはんを送れません（1日3個）'],
  ['soc.giftNone', '보낼 밥이 없어요. 상점에서 밥을 사 오세요', 'You have no Food to send. Buy some in the shop', '送るごはんがありません。ショップで買ってきてください'],
  ['soc.giftFull', '받는 친구의 밥 창고가 가득해요', 'Your friend\'s Food store is full', '相手のごはん倉庫がいっぱいです'],
  ['soc.giftSent', '밥을 보냈어요', 'Food sent', 'ごはんを送りました'],
  ['soc.giftNote', '이(가) 밥을 보냈어요', ' sent you Food', 'さんがごはんを送ってくれました'],
  ['soc.ideaText', '이름, 설명, 성격의 글자 수나 문자를 확인하세요', 'Check the length and characters of the name, description and temper', '名前、説明、性格の文字数や文字を確認してください'],
  ['soc.ideaImages', '그림은 3장까지 올릴 수 있어요', 'You can upload up to 3 pictures', '絵は3枚までアップロードできます'],
  ['soc.ideaWeek', '아이디어는 일주일에 3개까지 낼 수 있어요', 'You can submit up to 3 ideas a week', 'アイデアは1週間に3個まで投稿できます'],
  ['soc.ideaPending', '검토를 기다리는 아이디어가 너무 많아요. 결과가 나온 뒤에 내 주세요', 'Too many ideas are waiting for review. Submit more after a result', '審査待ちのアイデアが多すぎます。結果が出てから投稿してください'],
  ['soc.ideaFull', '지금은 아이디어를 더 받을 수 없어요', 'We cannot take more ideas right now', '今はこれ以上アイデアを受け付けられません'],
  ['soc.ideaGone', '그런 아이디어는 없어요', 'There is no such idea', 'そのアイデアはありません'],
  ['soc.ideaOwn', '내 아이디어에는 신고할 수 없어요', 'You cannot report your own idea', '自分のアイデアは通報できません'],
  ['soc.ideaReported', '신고했어요. 여러 명이 신고하면 목록에서 숨겨져요', 'Reported. An idea reported by several people is hidden from the list', '通報しました。複数の人が通報すると一覧から隠れます'],
  ['soc.ideaVerdict', '승인, 거절, 복구, 삭제 중 하나여야 해요', 'Choose approve, reject, restore or delete', '承認、却下、復元、削除のいずれかにしてください'],
  ['soc.ideaReason', '거절하는 이유를 적어 주세요', 'Write the reason for rejecting', '却下する理由を入力してください'],
  ['soc.adminOnly', '관리자만 할 수 있어요', 'Only the admin can do this', '管理者だけができます'],
  ['soc.friend', '친구', 'Friend', 'ともだち'],
  ['soc.anon', '익명', 'Anonymous', '匿名'],
  ['soc.giftN', ' ({n}개)', ' ({n})', '（{n}個）'],

  /* ---- names the clients show ---- */
  ['pet.aimon', '아이몬', 'Aimon', 'アイモン'],
  ['stat.str', '힘', 'Strength', 'ちから'],
  ['stat.agi', '민첩', 'Agility', 'すばやさ'],
  ['stat.int', '지능', 'Intelligence', 'ちのう'],
  ['stat.vit', '체력', 'Vitality', 'たいりょく'],
  ['stage.0', '알', 'Egg', 'たまご'],
  ['stage.1', '아기', 'Baby', 'ベビー'],
  ['stage.2', '파트너', 'Partner', 'パートナー'],
  ['line.nyamo', '냐모', 'Nyamo', 'ニャモ'],
  ['line.dambi', '담비', 'Dambi', 'ダンビ'],
  ['form.nyamo-egg', '냐모 알', 'Nyamo Egg', 'ニャモのたまご'],
  ['form.nyamong', '냐몽', 'Nyamong', 'ニャモン'],
  ['form.nyamo', '냐모', 'Nyamo', 'ニャモ'],
  ['form.dambi-egg', '담비 알', 'Dambi Egg', 'ダンビのたまご'],
  ['form.damkong', '담콩', 'Damkong', 'ダムコン'],
  ['form.dambi', '담비', 'Dambi', 'ダンビ'],

  /* ---- shop ---- */
  ['shop.currency', '코인', 'Coins', 'コイン'],
  ['shop.respec.name', '능력치 초기화', 'Stat reset', 'ステータスリセット'],
  ['shop.respec.desc', '나눠 준 능력치 포인트를 모두 돌려받아요. 처음부터 다시 나눌 수 있어요.', 'Get back every stat point you spent and split them again from scratch.', '振り分けたステータスポイントがすべて戻ります。最初から振り直せます。'],
  ['shop.rename.name', '이름 변경권', 'Name Change Ticket', '名前変更券'],
  ['shop.rename.desc', '아이몬 한 마리의 이름을 바꿔요. 산 즉시 바로 적용돼요.', 'Rename one Aimon. It applies as soon as you buy it.', 'アイモン1匹の名前を変えます。購入するとすぐに反映されます。'],
  ['shop.egg-dambi.name', '담비 알', 'Dambi Egg', 'ダンビのたまご'],
  ['shop.egg-dambi.desc', '새 아이몬 담비를 알부터 키워요. 30분 화면에 켜 두면 부화하고, 레벨 5에 담비로 자라요.', 'Raise a new Aimon, Dambi, from an egg. Keep the screen on for 30 minutes to hatch it; at level 5 it grows into Dambi.', '新しいアイモン、ダンビをたまごから育てます。画面を30分つけておくと孵化し、レベル5でダンビに成長します。'],
  ['shop.egg-nyamo.name', '냐모 알', 'Nyamo Egg', 'ニャモのたまご'],
  ['shop.egg-nyamo.desc', '새 아이몬 냐모를 알부터 키워요. 30분 화면에 켜 두면 부화하고, 레벨 5에 냐모로 자라요.', 'Raise a new Aimon, Nyamo, from an egg. Keep the screen on for 30 minutes to hatch it; at level 5 it grows into Nyamo.', '新しいアイモン、ニャモをたまごから育てます。画面を30分つけておくと孵化し、レベル5でニャモに成長します。'],
  ['shop.food.name', '밥', 'Food', 'ごはん'],
  ['shop.food.desc', '아이몬에게 밥을 한 번 줘요. 조금 자라고 친해져요. 배틀에서 큰 진화로 아기가 됐다면 밥 3번과 4시간 휴식이면 원래대로 돌아와요. 20개까지 가질 수 있어요.', 'Feed an Aimon once. She grows a little and gets closer to you. If a big evolution in battle turned her into a Baby, 3 meals and 4 hours of rest bring her back. You can hold up to 20.', 'アイモンにごはんを1回あげます。少し成長して仲良くなります。バトルの大進化でベビーになったときは、ごはん3回と4時間の休憩で元に戻ります。20個まで持てます。'],
  ['shop.battle-form.name', '배틀 모습 유지', 'Keep battle form', 'バトルの姿をキープ'],
  ['shop.battle-form.desc', '배틀에서 진화한 모습(3단계 이상)을 24시간 동안 화면에 보여 줘요.', 'Show the form she evolved into in battle (stage 3 or higher) on screen for 24 hours.', 'バトルで進化した姿（3段階以上）を24時間、画面に表示します。'],
  ['shop.battle-form.soon', '배틀이 열리면 판매해요', 'On sale when battles open', 'バトルが解放されたら販売します'],
  ['e.eggRespecNone', '되돌릴 능력치가 없어요', 'There are no stat points to give back', '戻せるステータスがありません'],
  ['e.sameName', '지금 이름과 같아요', 'That is her current name', '今の名前と同じです'],
  ['e.pickRename', '바꿀 아이몬을 골라 주세요', 'Pick the Aimon to rename', '名前を変えるアイモンを選んでください'],
  ['e.noAimons', '아이몬이 없어요', 'There are no Aimons', 'アイモンがいません'],
  ['e.foodMax', '밥은 {n}개까지 가질 수 있어요', 'You can hold up to {n} Food', 'ごはんは{n}個まで持てます'],

  /* ---- parcels (Parcel.js PARCEL_TEXT_) ---- */
  ['parcel.device', '보낼 기기를 찾지 못했어요', 'The device to send to was not found', '送り先の機器が見つかりません'],
  ['parcel.self', '이 기기로는 보낼 수 없어요', 'You cannot send to this same device', 'この機器には送れません'],
  ['parcel.size', '파일은 50MB까지 보낼 수 있어요', 'Files can be up to 50 MB', 'ファイルは50MBまで送れます'],
  ['parcel.empty', '빈 파일은 보낼 수 없어요', 'An empty file cannot be sent', '空のファイルは送れません'],
  ['parcel.day', '오늘은 파일을 더 보낼 수 없어요. 내일 다시 보내 주세요', 'No more files can be sent today. Please try again tomorrow', '今日はこれ以上ファイルを送れません。明日もう一度送ってください'],
  ['parcel.none', '그 파일을 찾지 못했어요', 'That file was not found', 'そのファイルが見つかりません'],
  ['parcel.notYours', '이 기기가 보낸 파일이 아니에요', 'This device did not send that file', 'この機器が送ったファイルではありません'],
  ['parcel.notForYou', '이 기기로 온 파일이 아니에요', 'That file was not sent to this device', 'この機器に届いたファイルではありません'],
  ['parcel.notReady', '아직 올리는 중인 파일이에요', 'That file is still uploading', 'そのファイルはまだアップロード中です'],
  ['parcel.setup', '파일 보내기가 아직 준비되지 않았어요', 'Sending files is not set up yet', 'ファイル送信はまだ準備できていません'],
];

/* the three tables, built from the rows */
var MSG_ = (function () {
  var t = { ko: {}, en: {}, ja: {} };
  MSG_ROWS_.forEach(function (r) { t.ko[r[0]] = r[1]; t.en[r[0]] = r[2]; t.ja[r[0]] = r[3]; });
  return t;
})();

/* a text of the table in the request's language, {name} parts filled from vars */
function T_(id, vars) {
  var s = (MSG_[LANG_NOW_] || MSG_.ko)[id];
  if (s === undefined) s = MSG_.ko[id];
  if (s === undefined) return String(id);
  if (vars) Object.keys(vars).forEach(function (k) { s = s.split('{' + k + '}').join(String(vars[k])); });
  return s;
}

/* a name with no row yet (a new form, line or shop item) keeps its Korean source text instead of showing the id */
function Tor_(id, ko) { return MSG_.ko[id] === undefined ? String(ko == null ? '' : ko) : T_(id); }

var KO_RE_ = null;
function koTemplates_() {
  if (KO_RE_) return KO_RE_;
  KO_RE_ = [];
  Object.keys(MSG_.ko).forEach(function (id) {
    if (id.indexOf('e.') !== 0 && id.indexOf('soc.') !== 0 && id.indexOf('eng.') !== 0) return;
    var parts = MSG_.ko[id].split(/\{[a-z]+\}/i), names = (MSG_.ko[id].match(/\{[a-z]+\}/gi) || []).map(function (x) { return x.slice(1, -1); });
    var esc = parts.map(function (p) { return p.replace(/[.*+?^${}()|[\]\\]/g, '\\$&'); });
    KO_RE_.push({ id: id, names: names, re: new RegExp('^' + esc.join('(.+?)') + '$') });
  });
  return KO_RE_;
}

/* the Korean text of a throw site -> the same text in the request's language (Korean and unknown texts stay as they are) */
function trKo_(text) {
  if (LANG_NOW_ === 'ko' || !/[가-힣]/.test(text)) return text;
  var list = koTemplates_(), i, m;
  for (i = 0; i < list.length; i++) {
    m = list[i].re.exec(text);
    if (m) {
      var vars = {};
      list[i].names.forEach(function (n, j) { vars[n] = m[j + 1]; });
      return T_(list[i].id, vars);
    }
  }
  return text;
}

/* `kind: text` -> the text translated, the kind untouched (an unknown prefix such as `offline: ` stays too) */
function trErr_(msg) {
  if (LANG_NOW_ === 'ko') return msg;
  var m = /^([a-z_]+): ([\s\S]*)$/.exec(msg);
  if (!m) return msg;
  var rest = m[2], again = /^([a-z_]+): ([\s\S]*)$/.exec(rest);
  var t = trKo_(rest);
  if (t !== rest) return m[1] + ': ' + t;
  if (again) { t = trKo_(again[2]); if (t !== again[2]) return m[1] + ': ' + again[1] + ': ' + t; }
  return msg;
}
