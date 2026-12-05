# Aimon Studio (아이몬 스튜디오)

The "Aimon" tab of z: a development console for the Aimon cyber-pet. One self-contained file, `studio.html`
(no build step, standard library only): a dex of every species line and form, a form page (clips, hubs,
sources, plan, brief, history), an APNG animation analyzer that mirrors `tools/aimon_anim_check.py`
(drawings, timing, pop, foot slide, loop seam, 60 Hz grid, clip-to-clip seam compare), and a wizard that orders
a new species line. Orders start a Claude Code session through z's AI tab (`ai/orders`).

## Contract with z
z's loader fetches `studio/studio.html` from GitHub, puts this first in `<head>` and runs it in an iframe:

    window.AIMON_STUDIO = { api, token, owner, repo, ref };   // token "dev" = no Authorization header

Data comes only from the GitHub REST API (commits, recursive tree, raw blobs, commits by path, actions runs).
Blobs are cached forever in the Cache API (`aimon-studio-blobs`). A 401 shows a button calling
`window.AIMON_STUDIO_RESET()`. Embedded in z (`window.parent.__combo`) the page uses `__comboClaude`
(`db`, `ai`) for orders; outside z the order button copies the text.

## Run
    python -X utf8 studio/dev.py [--port 8765]   # serves the page + a GitHub API emulation over the local HEAD + a fake z bridge
    python -X utf8 studio/ui_test.py             # Playwright test (1280x800 and 360x780); prints PASS; screenshots in studio/out/

Keys: `/` search, space play, left/right step, `[` `]` speed, `o` onion, `m` mirror.
