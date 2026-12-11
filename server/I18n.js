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
  ['rate.socialset', '닉네임 바꾸기', 'nickname change', 'ニックネーム変更'],
  ['rate.idea', '아이디어 내기', 'idea', 'アイデア投稿'],
  ['rate.ideareport', '신고', 'report', '通報'],
  ['rate.parcel', '파일 보내기', 'sending files', 'ファイル送信'],
  ['rate.note', '메모', 'notes', 'メモ'],
  ['rate.alarm', '알람', 'alarms', 'アラーム'],
  ['rate.cal', '달력', 'calendar', 'カレンダー'],
  ['rate.draft', '쓰던 글', 'draft', '下書き'],

  /* ---- Social.js ---- */
  ['soc.nickBad', '닉네임은 2~12자로 지어 주세요. @와 줄바꿈은 쓸 수 없어요', 'Nicknames are 2 to 12 characters. @ and line breaks are not allowed', 'ニックネームは2〜12文字にしてください。@と改行は使えません'],
  ['soc.ideaText', '이름, 설명, 성격의 글자 수나 문자를 확인하세요', 'Check the length and characters of the name, description and temper', '名前、説明、性格の文字数や文字を確認してください'],
  ['soc.ideaImages', '그림은 3장까지 올릴 수 있어요', 'You can upload up to 3 pictures', '絵は3枚までアップロードできます'],
  ['soc.ideaWeek', '아이디어는 일주일에 3개까지 낼 수 있어요', 'You can submit up to 3 ideas a week', 'アイデアは1週間に3個まで投稿できます'],
  ['soc.ideaPending', '검토를 기다리는 아이디어가 너무 많아요. 결과가 나온 뒤에 내 주세요', 'Too many ideas are waiting for review. Submit more after a result', '審査待ちのアイデアが多すぎます。結果が出てから投稿してください'],
  ['soc.ideaFull', '지금은 아이디어를 더 받을 수 없어요', 'We cannot take more ideas right now', '今はこれ以上アイデアを受け付けられません'],
  ['soc.ideaGone', '그런 아이디어는 없어요', 'There is no such idea', 'そのアイデアはありません'],
  ['soc.ideaOwn', '내 아이디어에는 신고할 수 없어요', 'You cannot report your own idea', '自分のアイデアは通報できません'],
  ['soc.ideaVerdict', '승인, 거절, 복구, 삭제 중 하나여야 해요', 'Choose approve, reject, restore or delete', '承認、却下、復元、削除のいずれかにしてください'],
  ['soc.ideaReason', '거절하는 이유를 적어 주세요', 'Write the reason for rejecting', '却下する理由を入力してください'],
  ['soc.adminOnly', '관리자만 할 수 있어요', 'Only the admin can do this', '管理者だけができます'],
  ['soc.anon', '익명', 'Anonymous', '匿名'],
  ['soc.monthNotApproved', '승인된 아이디어만 이달의 아이디어로 고를 수 있어요', 'Only an approved idea can be the idea of the month', '承認済みのアイデアだけを今月のアイデアにできます'],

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
  ['line.porong', '포롱', 'Porong', 'ポロン'],
  ['form.porong-egg', '포롱 알', 'Porong Egg', 'ポロンのたまご'],
  ['form.pokong', '포콩', 'Pokong', 'ポコン'],
  ['form.porong', '포롱', 'Porong', 'ポロン'],
  ['line.cogi', '코기', 'Cogi', 'コギ'],
  ['form.cogi-egg', '코기 알', 'Cogi Egg', 'コギのたまご'],
  ['form.kokong', '코콩', 'Kokong', 'ココン'],
  ['form.cogi', '코기', 'Cogi', 'コギ'],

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
  ['shop.egg-porong.name', '포롱 알', 'Porong Egg', 'ポロンのたまご'],
  ['shop.egg-porong.desc', '새 아이몬 포롱을 알부터 키워요. 30분 화면에 켜 두면 부화하고, 레벨 5에 포롱으로 자라요.', 'Raise a new Aimon, Porong, from an egg. Keep the screen on for 30 minutes to hatch it; at level 5 it grows into Porong.', '新しいアイモン、ポロンをたまごから育てます。画面を30分つけておくと孵化し、レベル5でポロンに成長します。'],
  ['shop.egg-porong.soon', '그림이 완성되면 판매해요', 'On sale once the art is ready', '絵が完成したら販売します'],
  ['shop.egg-cogi.name', '코기 알', 'Cogi Egg', 'コギのたまご'],
  ['shop.egg-cogi.desc', '새 아이몬 코기를 알부터 키워요. 30분 화면에 켜 두면 부화하고, 레벨 5에 코기로 자라요.', 'Raise a new Aimon, Cogi, from an egg. Keep the screen on for 30 minutes to hatch it; at level 5 it grows into Cogi.', '新しいアイモン、コギをたまごから育てます。画面を30分つけておくと孵化し、レベル5でコギに成長します。'],
  ['shop.egg-cogi.soon', '그림이 완성되면 판매해요', 'On sale once the art is ready', '絵が完成したら販売します'],
  ['shop.food.name', '밥', 'Food', 'ごはん'],
  ['shop.food.desc', '아이몬에게 밥을 한 번 줘요. 조금 자라고 친해져요. 배틀에서 큰 진화로 아기가 됐다면 밥 3번과 4시간 휴식이면 원래대로 돌아와요. 20개까지 가질 수 있어요.', 'Feed an Aimon once. She grows a little and gets closer to you. If a big evolution in battle turned her into a Baby, 3 meals and 4 hours of rest bring her back. You can hold up to 20.', 'アイモンにごはんを1回あげます。少し成長して仲良くなります。バトルの大進化でベビーになったときは、ごはん3回と4時間の休憩で元に戻ります。20個まで持てます。'],
  ['shop.theme-night.name', '말풍선 테마: 밤하늘', 'Bubble theme: Night sky', '吹き出しテーマ：夜空'],
  ['shop.theme-night.desc', '말풍선과 카드가 깊은 남색 밤하늘 빛이 돼요. 산 뒤 설정에서 골라요.', 'The bubble and cards take a deep navy night-sky look. After buying, pick it in Settings.', '吹き出しとカードが深い紺色の夜空の色になります。購入後、設定で選べます。'],
  ['shop.theme-sakura.name', '말풍선 테마: 벚꽃', 'Bubble theme: Cherry blossom', '吹き出しテーマ：桜'],
  ['shop.theme-sakura.desc', '말풍선과 카드가 연분홍 벚꽃 빛이 돼요. 산 뒤 설정에서 골라요.', 'The bubble and cards take a pale pink cherry-blossom look. After buying, pick it in Settings.', '吹き出しとカードが淡いピンクの桜の色になります。購入後、設定で選べます。'],
  ['shop.theme-mint.name', '말풍선 테마: 민트', 'Bubble theme: Mint', '吹き出しテーマ：ミント'],
  ['shop.theme-mint.desc', '말풍선과 카드가 시원한 민트 빛이 돼요. 산 뒤 설정에서 골라요.', 'The bubble and cards take a cool mint look. After buying, pick it in Settings.', '吹き出しとカードが爽やかなミントの色になります。購入後、設定で選べます。'],
  ['shop.theme-mono.name', '말풍선 테마: 모노', 'Bubble theme: Mono', '吹き出しテーマ：モノ'],
  ['shop.theme-mono.desc', '말풍선과 카드가 흑백 모노톤이 돼요. 산 뒤 설정에서 골라요.', 'The bubble and cards turn black and white. After buying, pick it in Settings.', '吹き出しとカードが白黒のモノトーンになります。購入後、設定で選べます。'],
  ['shop.theme.owned', '이미 가지고 있는 테마예요', 'You already have this theme', 'すでに持っているテーマです'],
  ['shop.theme.unowned', '아직 사지 않은 테마예요. 상점에서 먼저 사 주세요', 'You have not bought this theme yet. Buy it in the shop first', 'まだ購入していないテーマです。先にショップで購入してください'],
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
  ['parcel.full', '가방이 가득 찼어요. 받을 기기에서 소환해 먼저 꺼내 주세요', 'The bag is full. Summon Aimon on another device to empty it first', 'かばんがいっぱいです。受け取る機器に呼んで先に取り出してください'],
  ['parcel.setup', '파일 보내기가 아직 준비되지 않았어요', 'Sending files is not set up yet', 'ファイル送信はまだ準備できていません'],
  /* ---- Links.js (바로가기) ---- */
  ['rate.links', '바로가기', 'shortcuts', 'ショートカット'],
  ['links.req', '바로가기 변경에는 요청 번호가 필요해요 (영문·숫자 8~64자)', 'A shortcut change needs a request id (8-64 of A-Z a-z 0-9 _ -)', 'ショートカットの変更にはリクエスト番号が必要です（英数字8〜64文字）'],
  ['links.label', '이름은 {c}자까지예요', 'A name is up to {c} characters', '名前は{c}文字までです'],
  ['links.target', '주소는 1~{c}자로 적어 주세요', 'An address is 1 to {c} characters', 'アドレスは1〜{c}文字で入力してください'],
  ['links.web', '웹 주소는 https:// 로 시작하고 공백이 없어야 해요', 'A web address starts with https:// and has no spaces', 'ウェブのアドレスは https:// で始まり、空白を含めないでください'],
  ['links.app', '앱은 패키지 이름(예: com.example.app)으로 등록해요', 'An app is added by its package name (e.g. com.example.app)', 'アプリはパッケージ名（例: com.example.app）で登録します'],
  ['links.pc', 'PC 프로그램은 C:\\폴더\\프로그램.exe 같은 내 PC의 경로여야 해요 (옵션·네트워크 경로는 안 돼요)', 'A PC program is a path on this PC such as C:\\Folder\\App.exe (no options, no network path)', 'PCのプログラムは C:\\フォルダ\\アプリ.exe のようなこのPCのパスです（オプション・ネットワークパスは不可）'],
  ['links.kind', '바로가기 종류가 올바르지 않아요', 'The shortcut type is not valid', 'ショートカットの種類が正しくありません'],
  ['links.perm', 'PC 프로그램은 PC에서, 앱은 폰에서만 등록할 수 있어요', 'A PC program can be added only on a PC, an app only on the phone', 'PCのプログラムはPCで、アプリはスマホでのみ登録できます'],
  ['links.none', '그 바로가기를 찾지 못했어요', 'That shortcut was not found', 'そのショートカットが見つかりません'],
  ['links.folder', '그 폴더를 찾지 못했어요', 'That folder was not found', 'そのフォルダが見つかりません'],
  ['links.folders', '폴더는 {n}개까지 만들 수 있어요', 'You can make up to {n} folders', 'フォルダは{n}個まで作れます'],
  ['links.folderName', '폴더 이름은 1~{c}자로 적어 주세요', 'A folder name is 1 to {c} characters', 'フォルダ名は1〜{c}文字で入力してください'],
  ['links.folderLoop', '폴더를 자기 안으로 옮길 수 없어요', 'A folder cannot go inside itself', 'フォルダを自分の中に移動できません'],
  ['links.add', '한 번에 1~{n}개까지 추가할 수 있어요', 'You can add 1 to {n} at a time', '一度に1〜{n}件まで追加できます'],
  ['links.icons', '아이콘은 {c}개까지 붙일 수 있어요', 'Up to {c} shortcuts can have an icon', 'アイコンは{c}個まで付けられます'],
  ['links.bytes', '바로가기 공간이 가득 찼어요. 안 쓰는 바로가기를 지워 주세요', 'The shortcut space is full. Delete some you do not use', 'ショートカットの容量がいっぱいです。使わないものを削除してください'],
  ['links.icon', '아이콘은 12KB 이하의 PNG여야 해요', 'An icon is a PNG of at most 12 KB', 'アイコンは12KB以下のPNGにしてください'],
  ['links.patch', '바꿀 내용이 없어요', 'There is nothing to change', '変更する内容がありません'],
  ['parcel.sizePlus', '파일은 1GB까지 보낼 수 있어요', 'Files can be up to 1 GB', 'ファイルは1GBまで送れます'],

  /* ---- Notes.js (메모) and Plus.js (아이몬 플러스) ---- */
  ['notes.text', '메모는 1~{c}자로 적어 주세요', 'A note is 1 to {c} characters', 'メモは1〜{c}文字で入力してください'],
  ['notes.full', '메모는 {n}개까지 둘 수 있어요. 끝낸 메모를 지워 주세요', 'You can keep up to {n} notes. Delete a finished one', 'メモは{n}件まで保存できます。終わったメモを削除してください'],
  ['notes.bytes', '메모 공간이 가득 찼어요. 긴 메모나 끝낸 메모를 지워 주세요', 'The notes are full. Delete a long or finished note', 'メモの容量がいっぱいです。長いメモや終わったメモを削除してください'],
  ['notes.arcfull', '보관함은 {a}개까지 둘 수 있어요. 보관함에서 지워 주세요', 'The archive holds up to {a} notes. Delete some from it', '保管庫には{a}件まで置けます。保管庫から削除してください'],
  ['notes.arcbytes', '보관함 공간이 가득 찼어요. 보관함에서 긴 메모를 지워 주세요', 'The archive is full. Delete a long note from it', '保管庫の容量がいっぱいです。保管庫から長いメモを削除してください'],
  ['notes.none', '그 메모를 찾지 못했어요', 'That note was not found', 'そのメモが見つかりません'],
  ['notes.req', '메모에는 요청 번호가 필요해요 (영문·숫자 8~64자)', 'A note change needs a request id (8-64 of A-Z a-z 0-9 _ -)', 'メモの変更にはリクエスト番号が必要です（英数字8〜64文字）'],
  ['notes.due', '메모 시간이 올바르지 않아요', 'The note time is not valid', 'メモの時刻が正しくありません'],
  ['notes.patch', '바꿀 내용이 없어요', 'There is nothing to change', '変更する内容がありません'],
  ['cal.text', '일정 제목은 1~{c}자로 적어 주세요', 'An event title is 1 to {c} characters', '予定のタイトルは1〜{c}文字で入力してください'],
  ['cal.note', '일정 메모는 {m}자까지 적을 수 있어요', 'An event note is at most {m} characters', '予定のメモは{m}文字までです'],
  ['cal.full', '일정은 {n}개까지 둘 수 있어요. 지난 일정을 지워 주세요', 'You can keep up to {n} events. Delete old ones', '予定は{n}件まで保存できます。過ぎた予定を削除してください'],
  ['cal.bytes', '달력 공간이 가득 찼어요. 지난 일정을 지워 주세요', 'The calendar is full. Delete old events', 'カレンダーの容量がいっぱいです。過ぎた予定を削除してください'],
  ['cal.none', '그 일정을 찾지 못했어요', 'That event was not found', 'その予定が見つかりません'],
  ['cal.req', '달력 변경에는 요청 번호가 필요해요 (영문·숫자 8~64자)', 'A calendar change needs a request id (8-64 of A-Z a-z 0-9 _ -)', 'カレンダーの変更にはリクエスト番号が必要です（英数字8〜64文字）'],
  ['cal.day', '날짜가 올바르지 않아요 (오늘 기준 5년 전부터 10년 뒤까지)', 'The date is not valid (from 5 years back to 10 years ahead)', '日付が正しくありません（5年前から10年後まで）'],
  ['cal.time', '시간이 올바르지 않아요', 'The time is not valid', '時刻が正しくありません'],
  ['cal.rep', '반복이 올바르지 않아요', 'The repeat is not valid', '繰り返しが正しくありません'],
  ['cal.patch', '바꿀 내용이 없어요', 'There is nothing to change', '変更する内容がありません'],
  ['cal.range', '볼 기간이 올바르지 않아요 (400일까지)', 'The range is not valid (up to 400 days)', '表示期間が正しくありません（400日まで）'],
  ['cal.note_cut', '구글 캘린더의 메모가 2000자보다 길어서 여기서는 고칠 수 없어요. 구글 캘린더에서 고쳐 주세요', 'This note is longer than 2000 characters on Google Calendar, so it cannot be edited here. Edit it in Google Calendar', 'Googleカレンダーのメモが2000文字を超えているため、ここでは編集できません。Googleカレンダーで編集してください'],
  ['cal.ro', '구글 캘린더에서 온 복잡한 반복 일정은 구글 캘린더에서 고쳐 주세요', 'A complex repeating event from Google Calendar is edited in Google Calendar', 'Googleカレンダーの複雑な繰り返し予定はGoogleカレンダーで編集してください'],
  ['cal.ex', '이 일정에서 뺄 수 있는 날짜가 가득 찼어요', 'This event cannot leave out more days', 'この予定から除外できる日がいっぱいです'],
  ['cal.parse', '일정을 알아듣지 못했어요. 예: 내일 7시 반 기상, 12월 25일 가족 모임, 매주 월요일 10시 회의 1시간', 'I could not read that event. Try: tomorrow 7:30 wake up, Dec 25 family dinner, every Monday 10am meeting 1h', '予定を読み取れませんでした。例: 明日7時半 起床、12月25日 家族の集まり、毎週月曜10時 会議 1時間'],
  ['cal.untitled', '(제목 없음)', '(no title)', '（タイトルなし）'],
  ['alarms.text', '언제 울릴지 알 수 없어요. 예: 내일 7시 반 기상, 20분 뒤 라면, 평일 오전 8시', 'I could not tell when to ring. Try: tomorrow 7:30 wake up, 20 min ramen, weekdays 8am', 'いつ鳴らすか分かりません。例: 明日7時半 起床、20分後 ラーメン、平日 午前8時'],
  ['alarms.past', '이미 지난 시간이에요', 'That time has already passed', 'もう過ぎた時刻です'],
  ['alarms.full', '알람은 {n}개까지 둘 수 있어요. 안 쓰는 알람을 지워 주세요', 'You can keep up to {n} alarms. Delete one you do not use', 'アラームは{n}個まで置けます。使わないアラームを削除してください'],
  ['alarms.none', '그 알람을 찾지 못했어요', 'That alarm was not found', 'そのアラームが見つかりません'],
  ['alarms.req', '알람에는 요청 번호가 필요해요 (영문·숫자 8~64자)', 'An alarm change needs a request id (8-64 of A-Z a-z 0-9 _ -)', 'アラームの変更にはリクエスト番号が必要です（英数字8〜64文字）'],
  ['alarms.label', '알람 이름은 {c}자까지예요', 'An alarm name is up to {c} characters', 'アラームの名前は{c}文字までです'],
  ['alarms.patch', '알람 설정이 올바르지 않아요', 'The alarm setting is not valid', 'アラームの設定が正しくありません'],
  ['plus.days', '기간은 0~{n}일이에요', 'The period is 0 to {n} days', '期間は0〜{n}日です'],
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
    if (id.indexOf('e.') !== 0 && id.indexOf('soc.') !== 0) return;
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
