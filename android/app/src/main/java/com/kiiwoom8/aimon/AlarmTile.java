package com.kiiwoom8.aimon;

import android.content.Context;
import android.graphics.drawable.Icon;
import android.os.Handler;
import android.os.Looper;
import android.service.quicksettings.Tile;
import android.service.quicksettings.TileService;

/* The quick settings tile (docs/ALARM_QUIET.md 23): 오늘 알람 끄기, or 되돌리기 while the alarms are off today. The tile is lit while
   they are off, and its subtitle says so. The switch is the one of the notice's 오늘 끄기 (Alarms.toggleToday): it is kept at once and
   sent when the server can take it, so the tile works offline too. Nothing here waits on the network. A failure is also a toast. */
public class AlarmTile extends TileService {
    private final Handler main = new Handler(Looper.getMainLooper());

    @Override public void onStartListening() { refresh(); }

    @Override public void onClick() {
        final Context app = getApplicationContext();
        Tx.init(app);
        new Thread(() -> {
            Alarms.OffResult r = Alarms.toggleToday(app);
            if (!r.ok) AlarmOffActivity.say(app, r.title);
            main.post(this::refresh);
        }, "aimon-alarm-tile").start();
    }

    /** the tile as the kept view says it is now */
    private void refresh() {
        Tile t = getQsTile();
        if (t == null) return;
        Tx.init(this);
        boolean off = Alarms.offUntil(Alarms.cached(this), System.currentTimeMillis()) > 0;
        t.setLabel(Tx.t("AQ_TILE"));
        t.setIcon(Icon.createWithResource(this, R.drawable.ic_tailmon));
        t.setState(off ? Tile.STATE_ACTIVE : Tile.STATE_INACTIVE);
        t.setSubtitle(off ? Tx.t("AQ_TILE_ON") : "");
        t.updateTile();
    }
}
