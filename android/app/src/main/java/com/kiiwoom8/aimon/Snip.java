package com.kiiwoom8.aimon;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.ContentResolver;
import android.content.ContentValues;
import android.content.Context;
import android.content.Intent;
import android.graphics.Bitmap;
import android.graphics.drawable.Icon;
import android.net.Uri;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.provider.MediaStore;
import android.widget.Toast;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.OutputStream;
import java.text.SimpleDateFormat;
import java.util.Date;
import java.util.Locale;

/* 캡처, the phone's snipping tool (the 화면 녹화 module's other half; the PC's is snip.c). One picture of the screen is taken
   with her own overlay hidden for that moment, then SnipActivity shows it frozen for a rectangle, a freeform lasso or the
   whole screen. The way to the picture:
   - PageAddressService's takeScreenshot (Android 11+) when its accessibility switch is on: no question asked;
   - else one MediaProjection frame: RecordActivity asks Android's capture consent, SnipGrabService takes the frame.
   The result goes on the clipboard as an image (SnipProvider's one file; a clip must name a content address), into
   Pictures/Aimon when the module's `snip_save` is on, and a notification offers 공유 and 열기. A protected window comes out
   black: that is told, never saved. Settings come from the account's `modules` document (`snip_mode`, `snip_save`), read here
   and written back (only `snip_mode`, only when the user picked another in the tool). Not run on a device. */
final class Snip {
    private Snip() {}

    static final String EX_SNIP = "snip", EX_MENU = "menu";
    private static final String CHANNEL = "snip";
    private static final int NOTE_ID = 7313;
    private static final long HIDE_MS = 350;   // her overlay and the dialog in front are gone before the frame is taken
    private static final long SHOW_MS = 120;   // she is back first: from behind another app Android 15 starts an activity only while an overlay of ours is visible
    private static final long ANSWER_MS = 3000;   // a takeScreenshot that never answers, an editor that never opens
    private static final Handler MAIN = new Handler(Looper.getMainLooper());

    /** TailmonService hides and shows her overlay (her bubble goes with it) */
    interface PetHider { void hide(boolean on); }

    private static volatile PetHider hider;
    static Bitmap pending;   // main thread: the picture on its way to SnipActivity

    static void setPetHider(PetHider h) { hider = h; }

    static void hidePet(boolean on) {
        PetHider h = hider;
        if (h != null) h.hide(on);
    }

    /* ------------------------------------------------------------ settings */

    static boolean on(Context c) { return Account.modules(c).optInt("record", 1) != 0; }

    static String mode(Context c) { return Account.modules(c).optString("snip_mode", "rect"); }

    static boolean saveFile(Context c) { return Account.modules(c).optInt("snip_save", 1) != 0; }

    /** The user picked another tool: `modules.snip_mode` (shown at once from the cache, then sent; the server and the PC keep
     *  the other keys). Only when it changed. */
    static void saveMode(Context c, String mode) {
        final Context app = c.getApplicationContext();
        if (mode.equals(mode(app))) return;
        final JSONObject next = Account.modules(app);
        try { next.put("snip_mode", mode); } catch (Exception e) { return; }
        Account.cache(app).edit().putString("modules", next.toString()).apply();
        new Thread(() -> {
            try {
                Account.Id id = Account.ensure(app);
                JSONObject v = Account.request(app, id, "put", new JSONArray().put("modules").put(next), 30000);
                Account.storeModules(app, id, v);
            } catch (Exception e) {
                android.util.Log.w("Aimon", "snip_mode not saved: " + e.getMessage());
            }
        }, "aimon-snip-mode").start();
    }

    /* ------------------------------------------------------------ taking the picture */

    /** main thread: whether takeScreenshot can be asked (no consent dialog) */
    static boolean quiet() { return Build.VERSION.SDK_INT >= 30 && PageAddressService.on(); }

    /** main thread: take the picture the quiet way; when Android refuses it, the consent way */
    static void shoot(Context c) {
        final Context app = c.getApplicationContext();
        if (!on(app)) { Toast.makeText(app, Tx.t("SR_OFF"), Toast.LENGTH_LONG).show(); return; }
        if (!quiet()) { viaConsent(app); return; }
        hidePet(true);
        MAIN.postDelayed(() -> {
            final boolean[] over = {false};
            final Runnable late = () -> { over[0] = true; hidePet(false); viaConsent(app); };
            MAIN.postDelayed(late, ANSWER_MS);
            PageAddressService.screenshot(bmp -> {
                MAIN.removeCallbacks(late);
                if (over[0]) { if (bmp != null) bmp.recycle(); return; }
                hidePet(false);
                if (bmp == null) viaConsent(app); else deliver(app, bmp);
            });
        }, HIDE_MS);
    }

    /** main thread: RecordActivity asks the capture consent, SnipGrabService takes one frame */
    static void viaConsent(Context app) {
        MAIN.postDelayed(() -> app.startActivity(new Intent(app, RecordActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK).putExtra(EX_SNIP, true)), SHOW_MS);
    }

    /** main thread: a picture was taken; a black one is a protected screen, else the editor opens over it */
    static void deliver(Context app, Bitmap bmp) {
        if (blank(bmp)) {
            bmp.recycle();
            Toast.makeText(app, Tx.t("SN_PROTECTED"), Toast.LENGTH_LONG).show();
            return;
        }
        if (pending != null) pending.recycle();
        pending = bmp;
        MAIN.postDelayed(() -> app.startActivity(new Intent(app, SnipActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_NO_ANIMATION)), SHOW_MS);
        MAIN.postDelayed(() -> {
            if (pending != bmp) return;
            pending = null;
            bmp.recycle();
            Toast.makeText(app, Tx.t("SN_FAIL", Tx.t("SN_NO_EDITOR")), Toast.LENGTH_LONG).show();
        }, ANSWER_MS);
    }

    /** main thread: the editor takes the picture; null when there is none (the activity came back after the process died) */
    static Bitmap take() {
        Bitmap b = pending;
        pending = null;
        return b;
    }

    private static boolean blank(Bitmap b) {
        int[] px = new int[48 * 48];
        for (int y = 0; y < 48; y++) {
            for (int x = 0; x < 48; x++) px[y * 48 + x] = b.getPixel(Math.min(b.getWidth() - 1, x * b.getWidth() / 48), Math.min(b.getHeight() - 1, y * b.getHeight() / 48));
        }
        return SnipGeometry.blank(px, 48, 48);
    }

    /* ------------------------------------------------------------ the result */

    /** Any thread: the user pressed 완료. The editor stays open until this crops `src` (a rectangle {l, t, r, b} of it, or the
     *  lasso's points inside `box`, or all of it), writes the PNG and tells; recycles `src`. */
    static void complete(Context c, Bitmap src, int tool, int[] box, float[] xs, float[] ys, int n, Runnable finished) {
        final Context app = c.getApplicationContext();
        final boolean file = saveFile(app);
        new Thread(() -> {
            Bitmap out = null;
            try {
                out = crop(src, tool, box, xs, ys, n);
                final Uri clip = SnipProvider.write(app, out);
                Uri stored = null;
                if (file) {
                    try { stored = store(app, out); }
                    catch (Exception e) { android.util.Log.w("Aimon", "snip file not saved: " + e.getMessage()); }
                }
                final Uri saved = stored;
                final String name = saved == null ? "" : String.valueOf(saved.getLastPathSegment());
                MAIN.post(() -> { try { told(app, clip, saved, name); } finally { finished.run(); } });
            } catch (Exception | OutOfMemoryError e) {
                final String why = e.getMessage() == null ? e.getClass().getSimpleName() : e.getMessage();
                MAIN.post(() -> { Toast.makeText(app, Tx.t("SN_FAIL", why), Toast.LENGTH_LONG).show(); finished.run(); });
            } finally {
                if (out != null && out != src) out.recycle();
                src.recycle();
            }
        }, "aimon-snip-save").start();
    }

    private static Bitmap crop(Bitmap src, int tool, int[] box, float[] xs, float[] ys, int n) {
        int w = src.getWidth(), h = src.getHeight();
        if (tool == SnipGeometry.SCREEN || box == null) return Bitmap.createBitmap(src, 0, 0, w, h);
        int bw = box[2] - box[0], bh = box[3] - box[1];
        if (tool == SnipGeometry.RECT) return Bitmap.createBitmap(src, box[0], box[1], bw, bh);
        int[] all = new int[w * h];
        src.getPixels(all, 0, w, 0, 0, w, h);
        int[] cut = SnipGeometry.lassoPixels(all, w, h, xs, ys, n, box);
        Bitmap out = Bitmap.createBitmap(bw, bh, Bitmap.Config.ARGB_8888);
        out.setPixels(cut, 0, bw, 0, 0, bw, bh);
        return out;
    }

    /** the PNG in Pictures/Aimon (MediaStore: no storage permission); null never, a failure throws */
    private static Uri store(Context app, Bitmap bmp) throws Exception {
        ContentResolver cr = app.getContentResolver();
        ContentValues cv = new ContentValues();
        cv.put(MediaStore.Images.Media.DISPLAY_NAME, "Aimon " + new SimpleDateFormat("yyyy-MM-dd HH.mm.ss", Locale.US).format(new Date()) + ".png");
        cv.put(MediaStore.Images.Media.MIME_TYPE, "image/png");
        cv.put(MediaStore.Images.Media.RELATIVE_PATH, "Pictures/Aimon");
        cv.put(MediaStore.Images.Media.IS_PENDING, 1);
        Uri uri = cr.insert(MediaStore.Images.Media.getContentUri(MediaStore.VOLUME_EXTERNAL_PRIMARY), cv);
        if (uri == null) throw new java.io.IOException(Tx.t("SR_E_FILE"));
        try (OutputStream o = cr.openOutputStream(uri)) {
            if (o == null || !bmp.compress(Bitmap.CompressFormat.PNG, 100, o)) throw new java.io.IOException(Tx.t("SR_E_OPEN"));
        } catch (Exception e) {
            cr.delete(uri, null, null);
            throw e;
        }
        ContentValues done = new ContentValues();
        done.put(MediaStore.Images.Media.IS_PENDING, 0);
        cr.update(uri, done, null, null);
        return uri;
    }

    /** main thread: the picture is on the clipboard; say so with 공유 and 열기 */
    private static void told(Context app, Uri clip, Uri saved, String name) {
        try {
            app.getSystemService(ClipboardManager.class).setPrimaryClip(ClipData.newUri(app.getContentResolver(), "Aimon", clip));
        } catch (Exception e) {
            android.util.Log.w("Aimon", "snip not on the clipboard: " + e.getMessage());
            Toast.makeText(app, Tx.t("SN_FAIL", "clipboard"), Toast.LENGTH_LONG).show();
            return;
        }
        String text = saved == null ? Tx.t("SN_DONE") : Tx.t("SN_DONE_FILE");
        Toast.makeText(app, text, Toast.LENGTH_SHORT).show();
        try {
            NotificationManager nm = app.getSystemService(NotificationManager.class);
            NotificationChannel ch = new NotificationChannel(CHANNEL, Tx.t("SN_CH"), NotificationManager.IMPORTANCE_LOW);
            ch.setDescription(Tx.t("SN_CH_DESC"));
            ch.setShowBadge(false);
            nm.createNotificationChannel(ch);
            Uri shown = saved != null ? saved : clip;
            Intent view = new Intent(Intent.ACTION_VIEW).setDataAndType(shown, "image/png").addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_ACTIVITY_NEW_TASK);
            Intent send = new Intent(Intent.ACTION_SEND).setType("image/png").putExtra(Intent.EXTRA_STREAM, shown).addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
            Intent chooser = Intent.createChooser(send, Tx.t("SN_SHARE")).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_GRANT_READ_URI_PERMISSION);
            PendingIntent openPi = PendingIntent.getActivity(app, 21, view, PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT);
            PendingIntent sharePi = PendingIntent.getActivity(app, 22, chooser, PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT);
            Notification n = new Notification.Builder(app, CHANNEL)
                    .setSmallIcon(android.R.drawable.ic_menu_camera)
                    .setContentTitle(text)
                    .setContentText(name.isEmpty() ? "" : name)
                    .setContentIntent(openPi)
                    .setAutoCancel(true)
                    .setTimeoutAfter(60_000)
                    .addAction(new Notification.Action.Builder(Icon.createWithResource(app, android.R.drawable.ic_menu_share), Tx.t("SN_SHARE"), sharePi).build())
                    .addAction(new Notification.Action.Builder(Icon.createWithResource(app, android.R.drawable.ic_menu_view), Tx.t("SN_OPEN"), openPi).build())
                    .build();
            nm.notify(NOTE_ID, n);
        } catch (Exception e) {
            android.util.Log.w("Aimon", "snip notification: " + e.getMessage());
        }
    }
}
