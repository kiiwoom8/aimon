# Aimon Studio (아이몬 스튜디오)

The "Aimon" tab of z: a development console for the Aimon cyber-pet. One self-contained file, `studio.html`
(no build step, standard library only): 도감 (every species line and form), form pages (clips, hubs, sources, plan,
brief, history), 분석 and 새 아이몬. Orders start a Claude Code session through z's AI tab (`ai/orders`). The line beside the PC names the model the
order runs on: that PC's Claude Code default (snapshot `models.def`), else "PC 기본 모델".

## 분석 (`#/analyze`, `#/clip/<line>/<form>/<clip>`)
Judges the 1x `clips/<id>.png` (the file `tools/aimon_anim_check.py` judges); the player shows `@4x`.
- **전체 검사** (no clip chosen): every clip of a form, or 이 종 전체, in one table (장, ms, 오류, 경고, 주요 문제, 팩 60Hz);
  문제만; one 수정 지시 for all failing clips. Results cached by blob sha + `CHECK_VER` + limits (localStorage `aimon-studio-check`).
- **판정**: drawings, length, pop, size wobble, centre jump, foot slide, loop seam, holds, edge, the pack's 60 Hz timing, and
  as the release checks measure them: 반투명 (ghost), 발 번짐 (paw blur, `aimon_playback_check.py`), 색 이탈 (off-palette against the
  reference drawing), 기준 높이; 잡티 (stray specks) is a studio-only warning.
- **Player**: onion skin, mirror, pivot, ground line, body box, 60 Hz grid; 보기 overlays (차이, 반투명, 색 이탈, 궤적, 잡티);
  자 · 픽셀 (hover: 1x x,y and RGBA; drag: length in px and % of body_height); 그림 띠 (every drawing); 9 metric charts.
- **내보내기**: drawing PNG, sprite sheet PNG, metrics CSV (download or copy).
- **비교 · 클립 이음새**, **이어 재생** (2-4 clips chained at their timing, seam numbers per joint), **이전 버전 비교** (any of the
  file's last 10 commits side by side on one clock, old / now / Δ table).

## 새 아이몬 (`#/new`)
The form (kept as a local draft, 초기화 clears it) plus tools whose results go into the order:
- **이름 · ID 검사**: line, egg and baby ids against the schema pattern and every existing line and form id (a bad or taken id
  blocks 보내기); Hangul / kana rules of `tools/species_server.mjs`; baby names suggested from the real lines (담비 → 담콩).
- **색 도우미**: dominant colours of the attached pictures (k-means in Lab); CIEDE2000 distance to every line's palette, the
  3 nearest listed, under 10 flagged as too close.
- **크기 비교**: every form of a stage on one ground line at its body_height, beside the new one (its picture or a box).
- **스탯 설계 · 모의 전투**: partner base, growth and 3 moves against SPECIES.md's stage budgets; `server/Battle.js` runs
  2,000 seeds at level 15 (6/6/6/6 points, sides swapped on even seeds as `tools/battle_test.mjs`) against every real
  partner; outside 40-60 % fails.
- **species.json 초안**: egg, baby and partner validated against `species.schema.json`; copied, downloaded, attached.
- **제작량 예상**: required clips, drawings, hubs and ChatGPT images per stage; days at 75 images a day.
- **ChatGPT 작업 JSON**: 4 concept variants for the me repo's `tools/chatgpt_images.py` (Nyamo and Dambi as style refs),
  attached as `concept-job.json`.

## Contract with z
z's loader fetches `studio/studio.html` from GitHub, puts this first in `<head>` and runs it in an iframe:

    window.AIMON_STUDIO = { api, token, owner, repo, ref };   // token "dev" = no Authorization header

Data comes only from the GitHub REST API (commits, recursive tree, raw blobs, commits by path, contents by ref, actions runs).
Blobs are cached forever in the Cache API (`aimon-studio-blobs`). A 401 shows a button calling
`window.AIMON_STUDIO_RESET()`. z runs the page as an `about:srcdoc` frame: `#/` links route through `location.hash` (a plain click would load z itself).
Embedded in z (`window.parent.__combo`) the page uses `__comboClaude`
(`db`, `ai`) for orders; outside z the order button copies the text.

## Run
    python -X utf8 studio/dev.py [--port 8765]   # serves the page + a GitHub API emulation over the local HEAD + a fake z bridge
    python -X utf8 studio/ui_test.py             # Playwright test (1280x800 and 360x780); prints PASS; screenshots in studio/out/

Keyboard focus survives every redraw (`focusSig` / `focusRestore` / `keepFocus` / `lock` in `studio.html`): a new commit's refresh,
the batch table's repaint, a select that changes the route, a busy button. The control is found again by `data-fk`, id, label, href
or text and its place among the same; a refresh also keeps the scroll position. One tab stop per batch row (its link), Space and Enter
on a focused button press that button (they do not play the clip), a form page's colour swatches are buttons.

Keys: `/` search, space play, left/right step, `[` `]` speed, `o` onion, `m` mirror.
