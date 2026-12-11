/* 바로가기 (shortcuts): server-only documents `links:0`..`links:f`, `linkmeta`, `linkuse`, `licon:<id>` (docs/SERVER.md "바로가기"). */

/* the change number of the shortcut list (every change writes `linkmeta`); the web page and the devices reload when it moves */
function linksSeq_(aid) { var d = read_(docKey_(aid, 'linkmeta')); return d ? Number(d.seq) || 0 : 0; }
