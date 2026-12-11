package com.kiiwoom8.aimon;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.Service;
import android.content.Intent;
import android.content.pm.ServiceInfo;
import android.graphics.Bitmap;
import android.graphics.PixelFormat;
import android.hardware.display.DisplayManager;
import android.hardware.display.VirtualDisplay;
import android.media.Image;
import android.media.ImageReader;
import android.media.projection.MediaProjection;
import android.media.projection.MediaProjectionManager;
import android.os.Build;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;
import android.os.SystemClock;
import android.util.DisplayMetrics;
import android.view.WindowManager;
import android.widget.Toast;

import java.nio.ByteBuffer;

/* The second way to a snip's picture (Snip): one MediaProjection frame, after RecordActivity got the capture consent. A
   foreground service of type mediaProjection (Android 14 asks for it before the projection is made) that lives for about
   a second: her overlay is hidden, the newest frame is kept until HIDE_MS has passed, it is copied to a bitmap, the
   projection ends and the editor opens. Not run on a device. */
public final class SnipGrabService extends Service {
    private static final String CHANNEL = "snip";
    private static final int NOTE_ID = 7314;
    private static final long WAIT_MS = 450, GIVE_UP_MS = 4000;
    private final Handler main = new Handler(Looper.getMainLooper());
    private MediaProjection projection;
    private MediaProjection.Callback projectionCb;
    private VirtualDisplay display;
    private ImageReader reader;
    private Image held;      // the newest frame so far
    private boolean busy, done;
    private int w, h;
    private long began;

    @Override public IBinder onBind(Intent in) { return null; }

    @Override public int onStartCommand(Intent in, int flags, int startId) {
        Tx.init(this);
        if (in == null || busy || !in.hasExtra(ScreenRecorder.EX_DATA)) { stopSelf(); return START_NOT_STICKY; }
        busy = true;
        try {
            NotificationManager nm = getSystemService(NotificationManager.class);
            nm.createNotificationChannel(new NotificationChannel(CHANNEL, Tx.t("SN_CH"), NotificationManager.IMPORTANCE_LOW));
            Notification n = new Notification.Builder(this, CHANNEL).setSmallIcon(android.R.drawable.ic_menu_camera)
                    .setContentTitle(Tx.t("SN_GRAB")).setOngoing(true).build();
            startForeground(NOTE_ID, n, ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PROJECTION);
            begin(in);
        } catch (Exception e) {
            fail(e);
        }
        return START_NOT_STICKY;
    }

    @SuppressWarnings("deprecation")
    private void begin(Intent in) {
        WindowManager wm = getSystemService(WindowManager.class);
        DisplayMetrics dm = new DisplayMetrics();
        wm.getDefaultDisplay().getRealMetrics(dm);
        began = SystemClock.uptimeMillis();
        w = dm.widthPixels;
        h = dm.heightPixels;
        MediaProjectionManager mpm = getSystemService(MediaProjectionManager.class);
        projection = mpm.getMediaProjection(in.getIntExtra(ScreenRecorder.EX_CODE, 0), (Intent) in.getParcelableExtra(ScreenRecorder.EX_DATA));
        if (projection == null) throw new IllegalStateException(Tx.t("SR_E_PERM"));
        projectionCb = new MediaProjection.Callback() {
            @Override public void onStop() { if (!done) fail(new IllegalStateException(Tx.t("SN_CANCELED"))); }
        };
        projection.registerCallback(projectionCb, main);   // required before createVirtualDisplay on Android 14
        reader = ImageReader.newInstance(w, h, PixelFormat.RGBA_8888, 2);
        reader.setOnImageAvailableListener(r -> {
            Image i = r.acquireLatestImage();
            if (i == null) return;
            if (held != null) held.close();
            held = i;
        }, main);
        display = projection.createVirtualDisplay("Aimon snip", w, h, dm.densityDpi, DisplayManager.VIRTUAL_DISPLAY_FLAG_AUTO_MIRROR, reader.getSurface(), null, null);
        Snip.hidePet(true);
        main.postDelayed(this::grab, WAIT_MS);
    }

    private void grab() {
        if (done) return;
        if (held == null) {   // no frame yet: wait a little more, then give up
            if (SystemClock.uptimeMillis() - began > GIVE_UP_MS) { fail(new IllegalStateException(Tx.t("SN_GRAB_NONE"))); return; }
            main.postDelayed(this::grab, 150);
            return;
        }
        Bitmap bmp = null;
        try {
            Image.Plane p = held.getPlanes()[0];
            ByteBuffer buf = p.getBuffer();
            int pad = p.getRowStride() - p.getPixelStride() * w;
            Bitmap padded = Bitmap.createBitmap(w + pad / p.getPixelStride(), h, Bitmap.Config.ARGB_8888);
            padded.copyPixelsFromBuffer(buf);
            bmp = padded.getWidth() == w ? padded : Bitmap.createBitmap(padded, 0, 0, w, h);
            if (bmp != padded) padded.recycle();
        } catch (Exception | OutOfMemoryError e) {
            fail(e);
            return;
        }
        finish();
        Snip.deliver(getApplicationContext(), bmp);
    }

    private void fail(Throwable e) {
        finish();
        String m = e.getMessage();
        Toast.makeText(getApplicationContext(), Tx.t("SN_FAIL", m == null || m.isEmpty() ? e.getClass().getSimpleName() : m), Toast.LENGTH_LONG).show();
    }

    private void finish() {
        if (done) return;
        done = true;
        main.removeCallbacksAndMessages(null);
        Snip.hidePet(false);
        if (held != null) { try { held.close(); } catch (Exception ignored) { } held = null; }
        if (display != null) { try { display.release(); } catch (Exception ignored) { } display = null; }
        if (reader != null) { try { reader.close(); } catch (Exception ignored) { } reader = null; }
        if (projection != null) {
            if (projectionCb != null) { try { projection.unregisterCallback(projectionCb); } catch (Exception ignored) { } }
            try { projection.stop(); } catch (Exception ignored) { }
            projection = null;
        }
        stopForeground(true);
        stopSelf();
    }

    @Override public void onDestroy() {
        finish();
        super.onDestroy();
    }
}
