/* 달력 (calendar): the server-only document `cal` (docs/SERVER.md "달력"). */

/* the change number of the calendar; the page and the devices reload when it moves */
function calSeq_(aid) { var d = read_(docKey_(aid, 'cal')); return d ? Number(d.seq) || 0 : 0; }
