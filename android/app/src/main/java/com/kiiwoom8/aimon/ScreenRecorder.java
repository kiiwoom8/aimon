package com.kiiwoom8.aimon;

import android.annotation.SuppressLint;
import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.ContentResolver;
import android.content.ContentValues;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.content.pm.ServiceInfo;
import android.graphics.Canvas;
import android.graphics.Rect;
import android.graphics.drawable.Icon;
import android.hardware.display.DisplayManager;
import android.hardware.display.VirtualDisplay;
import android.media.AudioFormat;
import android.media.AudioPlaybackCaptureConfiguration;
import android.media.AudioRecord;
import android.media.MediaCodec;
import android.media.MediaCodecInfo;
import android.media.MediaFormat;
import android.media.MediaMuxer;
import android.media.projection.MediaProjection;
import android.media.projection.MediaProjectionManager;
import android.net.Uri;
import android.os.Build;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;
import android.os.ParcelFileDescriptor;
import android.os.SystemClock;
import android.provider.MediaStore;
import android.util.DisplayMetrics;
import android.view.Surface;
import android.view.WindowManager;
import android.widget.Toast;

import org.json.JSONObject;

import java.io.IOException;
import java.nio.ByteBuffer;
import java.text.SimpleDateFormat;
import java.util.Date;
import java.util.Locale;


/* Screen recording on the phone, the counterpart of the PC's recorder.c. Two modes: the whole screen (MediaProjection
   into an H.264 encoder) and Aimon only on a green background (no projection: the pet is drawn into the encoder's
   surface by the PetPainter TailmonService registers). Optionally the device's own sound (AudioPlaybackCapture, AAC).
   The file is written straight into Movies/Aimon through MediaStore. RecordActivity asks the user (mode choice, mic
   permission, the system's screen-capture consent) and then starts this foreground service with the result. */
public class ScreenRecorder extends Service {
    /** draws Aimon at her on-screen position (screen pixels) onto c; false when she is not shown now */
    interface PetPainter { boolean paint(Canvas c); }

    static final String ACTION_STOP = "com.kiiwoom8.aimon.RECORD_STOP";
    static final String EX_MODE = "mode", EX_FPS = "fps", EX_AUDIO = "audio", EX_CODE = "code", EX_DATA = "data";
    private static final String CHANNEL = "record";
    private static final int NOTE_ID = 7311, DONE_ID = 7312;
    private static final int SAMPLE_RATE = 44100;

    private static volatile boolean recording;
    private static volatile ScreenRecorder instance;
    private static volatile PetPainter painter;
    private static volatile Runnable listener;
    private static final Handler MAIN = new Handler(Looper.getMainLooper());

    /* ------------------------------------------------------------ public API */

    /** any thread: a recording is running or starting */
    static boolean recording() { return recording; }

    /** main thread: stop if recording; else start per modules (ask -> RecordActivity shows the choice) */
    static void toggle(Context c, JSONObject modules) { toggle(c, modules, false); }

    /** `menu`: the bubble's 화면 녹화 shows 캡처 first, then the recording choices (RecordActivity) */
    static void toggle(Context c, JSONObject modules, boolean menu) {
        if (recording) { stop(c); return; }
        // a key the account never wrote has the server's default (server/Code.js MODULE_DEFAULTS_: record 1, audio 1)
        if (modules == null || modules.optInt("record", 1) == 0) {
            Toast.makeText(c, Tx.t("SR_OFF"), Toast.LENGTH_LONG).show();
            return;
        }
        String mode = modules.optString("record_mode", "ask");
        int fps = Math.max(10, Math.min(60, modules.optInt("record_fps", 30)));
        boolean audio = modules.optInt("record_audio", 1) == 1;
        c.startActivity(new Intent(c, RecordActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
                .putExtra(EX_MODE, mode).putExtra(EX_FPS, fps).putExtra(EX_AUDIO, audio).putExtra(Snip.EX_MENU, menu));
    }

    /** main thread: stop and save if recording */
    static void stop(Context c) {
        ScreenRecorder s = instance;
        if (s != null) s.finish(null);
    }

    /** main thread; TailmonService sets it in onCreate, null in onDestroy */
    static void setPetPainter(PetPainter p) { painter = p; }

    /** main thread; run on the main thread whenever recording starts or stops */
    static void setListener(Runnable onChange) { listener = onChange; }

    private static void setRecording(boolean on) {
        recording = on;
        MAIN.post(() -> {
            Runnable l = listener;
            if (l != null) l.run();
        });
    }

    /* ------------------------------------------------------------ state of one recording (main thread unless noted) */

    private boolean active, finishing;
    private boolean aimon, audioOn;
    private int fps, w, h, sw, sh, dpi;
    private long startUs;
    private String name = "", modeLabel = "";

    private MediaProjection projection;
    private MediaProjection.Callback projectionCb;
    private VirtualDisplay vdisplay;
    private MediaCodec vcodec, acodec;
    private Surface surface;
    private AudioRecord audioRecord;
    private MediaMuxer muxer;
    private ParcelFileDescriptor pfd;
    private Uri uri;
    private Thread videoThread, audioThread;

    private final Object muxLock = new Object();
    private boolean muxerStarted;                 // guarded by muxLock
    private int videoTrack = -1, audioTrack = -1; // guarded by muxLock
    private volatile boolean aborted, audioStop;
    private volatile String abortReason;

    private final Runnable tick = new Runnable() {
        @Override public void run() {
            if (finishing || !active) return;
            drawFrame();
            MAIN.postDelayed(this, Math.max(1, 1000 / Math.max(1, fps)));
        }
    };

    /* ------------------------------------------------------------ service lifecycle */

    @Override
    public IBinder onBind(Intent intent) { return null; }

    @Override
    public int onStartCommand(Intent in, int flags, int startId) {
        Tx.init(this);
        if (in != null && ACTION_STOP.equals(in.getAction())) {
            if (active) finish(null); else stopSelf();
            return START_NOT_STICKY;
        }
        if (in == null || active) {
            if (!active) stopSelf();
            return START_NOT_STICKY;
        }
        active = true;
        instance = this;
        setRecording(true);
        aimon = "aimon".equals(in.getStringExtra(EX_MODE));
        modeLabel = aimon ? Tx.t("SR_MODE_AIMON") : Tx.t("SR_MODE_SCREEN");
        boolean hasProjection = in.hasExtra(EX_DATA);
        // startForeground must come first: the service was started with startForegroundService
        try {
            startForegroundNow(hasProjection);
        } catch (Exception e) {
            finish(Tx.t("SR_NOTIF_FAIL", e.getMessage()));
            return START_NOT_STICKY;
        }
        try {
            begin(in, hasProjection);
        } catch (Exception e) {
            String m = e.getMessage();
            finish(m == null || m.isEmpty() ? e.getClass().getSimpleName() : m);
        }
        return START_NOT_STICKY;
    }

    @Override
    public void onDestroy() {
        MAIN.removeCallbacks(tick);
        if (instance == this) instance = null;
        if (recording) setRecording(false);
        super.onDestroy();
    }

    @SuppressWarnings("deprecation")
    private void startForegroundNow(boolean hasProjection) {
        NotificationManager nm = getSystemService(NotificationManager.class);
        NotificationChannel ch = new NotificationChannel(CHANNEL, Tx.t("SR_CH"), NotificationManager.IMPORTANCE_LOW);
        ch.setDescription(Tx.t("SR_CH_DESC"));
        ch.setShowBadge(false);
        nm.createNotificationChannel(ch);

        PendingIntent stopPi = PendingIntent.getService(this, 1,
                new Intent(this, ScreenRecorder.class).setAction(ACTION_STOP), PendingIntent.FLAG_IMMUTABLE);
        Notification n = new Notification.Builder(this, CHANNEL)
                .setSmallIcon(android.R.drawable.presence_video_online)
                .setContentTitle(Tx.t("SR_TITLE"))
                .setContentText(Tx.t("SR_TEXT", modeLabel))
                .setOngoing(true)
                .setShowWhen(true)
                .setUsesChronometer(true)
                .setWhen(System.currentTimeMillis())
                .addAction(new Notification.Action.Builder(
                        Icon.createWithResource(this, android.R.drawable.ic_media_pause), Tx.t("SR_STOP"), stopPi).build())
                .build();
        if (hasProjection) {
            startForeground(NOTE_ID, n, ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PROJECTION);
        } else if (Build.VERSION.SDK_INT >= 34) {
            startForeground(NOTE_ID, n, ServiceInfo.FOREGROUND_SERVICE_TYPE_SPECIAL_USE);
        } else {
            startForeground(NOTE_ID, n);
        }
    }

    /* ------------------------------------------------------------ setup */

    @SuppressWarnings("deprecation")
    private void begin(Intent in, boolean hasProjection) throws Exception {
        fps = Math.max(10, Math.min(60, in.getIntExtra(EX_FPS, 30)));
        boolean wantAudio = in.getBooleanExtra(EX_AUDIO, false) && hasProjection
                && checkSelfPermission(android.Manifest.permission.RECORD_AUDIO) == PackageManager.PERMISSION_GRANTED;

        WindowManager wm = getSystemService(WindowManager.class);
        if (Build.VERSION.SDK_INT >= 30) {
            Rect b = wm.getMaximumWindowMetrics().getBounds();
            sw = b.width();
            sh = b.height();
        } else {
            DisplayMetrics dm = new DisplayMetrics();
            wm.getDefaultDisplay().getRealMetrics(dm);
            sw = dm.widthPixels;
            sh = dm.heightPixels;
        }
        dpi = getResources().getDisplayMetrics().densityDpi;
        startUs = System.nanoTime() / 1000;

        // the file first, so a failure later has one row to delete
        name = "Aimon " + new SimpleDateFormat("yyyy-MM-dd HH.mm.ss", Locale.US).format(new Date()) + " " + modeLabel + ".mp4";
        ContentResolver cr = getContentResolver();
        ContentValues cv = new ContentValues();
        cv.put(MediaStore.Video.Media.DISPLAY_NAME, name);
        cv.put(MediaStore.Video.Media.MIME_TYPE, "video/mp4");
        cv.put(MediaStore.Video.Media.RELATIVE_PATH, "Movies/Aimon");
        cv.put(MediaStore.Video.Media.IS_PENDING, 1);
        uri = cr.insert(MediaStore.Video.Media.getContentUri(MediaStore.VOLUME_EXTERNAL_PRIMARY), cv);
        if (uri == null) throw new IOException(Tx.t("SR_E_FILE"));
        pfd = cr.openFileDescriptor(uri, "rw");   // MediaMuxer seeks back to write the index: read-write
        if (pfd == null) throw new IOException(Tx.t("SR_E_OPEN"));
        muxer = new MediaMuxer(pfd.getFileDescriptor(), MediaMuxer.OutputFormat.MUXER_OUTPUT_MPEG_4);

        // video encoder: the real screen size, long edge at most 1920 (1280 when the device refuses that)
        try {
            openVideo(1920);
        } catch (Exception e) {
            releaseVideo();
            openVideo(1280);
        }

        if (hasProjection) {
            MediaProjectionManager mpm = getSystemService(MediaProjectionManager.class);
            Intent data = in.getParcelableExtra(EX_DATA);
            projection = mpm.getMediaProjection(in.getIntExtra(EX_CODE, 0), data);
            if (projection == null) throw new IOException(Tx.t("SR_E_PERM"));
            // required before createVirtualDisplay on Android 14; also the user ending it from the system chip
            projectionCb = new MediaProjection.Callback() {
                @Override public void onStop() { finish(null); }
            };
            projection.registerCallback(projectionCb, MAIN);
        }

        if (wantAudio) {
            try {
                openAudio();
                audioOn = true;
            } catch (Exception e) {
                releaseAudio();
                audioOn = false;
                Toast.makeText(this, Tx.t("SR_NOSOUND", e.getClass().getSimpleName()), Toast.LENGTH_SHORT).show();
            }
        }

        videoThread = new Thread(this::videoLoop, "aimon-rec-video");
        videoThread.start();
        if (audioOn) {
            audioThread = new Thread(this::audioLoop, "aimon-rec-audio");
            audioThread.start();
        }

        if (aimon) {
            drawFrame();                      // at least one frame right away: the file is never empty
            MAIN.postDelayed(tick, Math.max(1, 1000 / fps));
        } else {
            vdisplay = projection.createVirtualDisplay("Aimon recording", w, h, dpi,
                    DisplayManager.VIRTUAL_DISPLAY_FLAG_AUTO_MIRROR, surface, null, null);
        }
    }

    private static int even(float v) { return Math.max(2, Math.round(v) & ~1); }

    private void openVideo(int longEdge) throws IOException {
        float k = Math.min(1f, (float) longEdge / Math.max(sw, sh));
        w = even(sw * k);
        h = even(sh * k);
        long bps = (long) w * h * fps / 10;
        bps = Math.max(2_000_000L, Math.min(16_000_000L, bps));
        MediaFormat f = MediaFormat.createVideoFormat(MediaFormat.MIMETYPE_VIDEO_AVC, w, h);
        f.setInteger(MediaFormat.KEY_COLOR_FORMAT, MediaCodecInfo.CodecCapabilities.COLOR_FormatSurface);
        f.setInteger(MediaFormat.KEY_BIT_RATE, (int) bps);
        f.setInteger(MediaFormat.KEY_FRAME_RATE, fps);
        f.setInteger(MediaFormat.KEY_I_FRAME_INTERVAL, 1);
        // a steady stream while the screen is still
        f.setLong(MediaFormat.KEY_REPEAT_PREVIOUS_FRAME_AFTER, 1_000_000L / fps);
        vcodec = MediaCodec.createEncoderByType(MediaFormat.MIMETYPE_VIDEO_AVC);
        vcodec.configure(f, null, null, MediaCodec.CONFIGURE_FLAG_ENCODE);
        surface = vcodec.createInputSurface();
        vcodec.start();
    }

    private void releaseVideo() {
        if (surface != null) { try { surface.release(); } catch (Exception ignored) { } surface = null; }
        if (vcodec != null) {
            try { vcodec.stop(); } catch (Exception ignored) { }
            try { vcodec.release(); } catch (Exception ignored) { }
            vcodec = null;
        }
    }

    @SuppressLint("MissingPermission")
    private void openAudio() throws IOException {
        AudioPlaybackCaptureConfiguration cfg = new AudioPlaybackCaptureConfiguration.Builder(projection)
                .addMatchingUsage(android.media.AudioAttributes.USAGE_MEDIA)
                .addMatchingUsage(android.media.AudioAttributes.USAGE_GAME)
                .addMatchingUsage(android.media.AudioAttributes.USAGE_UNKNOWN)
                .build();
        AudioFormat af = new AudioFormat.Builder()
                .setEncoding(AudioFormat.ENCODING_PCM_16BIT)
                .setSampleRate(SAMPLE_RATE)
                .setChannelMask(AudioFormat.CHANNEL_IN_STEREO)
                .build();
        int min = AudioRecord.getMinBufferSize(SAMPLE_RATE, AudioFormat.CHANNEL_IN_STEREO, AudioFormat.ENCODING_PCM_16BIT);
        audioRecord = new AudioRecord.Builder()
                .setAudioFormat(af)
                .setBufferSizeInBytes(Math.max(8192, min * 2))
                .setAudioPlaybackCaptureConfig(cfg)
                .build();
        if (audioRecord.getState() != AudioRecord.STATE_INITIALIZED) throw new IOException(Tx.t("SR_E_MIC"));
        MediaFormat f = MediaFormat.createAudioFormat(MediaFormat.MIMETYPE_AUDIO_AAC, SAMPLE_RATE, 2);
        f.setInteger(MediaFormat.KEY_AAC_PROFILE, MediaCodecInfo.CodecProfileLevel.AACObjectLC);
        f.setInteger(MediaFormat.KEY_BIT_RATE, 128000);
        f.setInteger(MediaFormat.KEY_MAX_INPUT_SIZE, 16384);
        acodec = MediaCodec.createEncoderByType(MediaFormat.MIMETYPE_AUDIO_AAC);
        acodec.configure(f, null, null, MediaCodec.CONFIGURE_FLAG_ENCODE);
        acodec.start();
    }

    private void releaseAudio() {
        if (audioRecord != null) {
            try { audioRecord.stop(); } catch (Exception ignored) { }
            try { audioRecord.release(); } catch (Exception ignored) { }
            audioRecord = null;
        }
        if (acodec != null) {
            try { acodec.stop(); } catch (Exception ignored) { }
            try { acodec.release(); } catch (Exception ignored) { }
            acodec = null;
        }
    }

    /* ------------------------------------------------------------ Aimon-only frames (main thread) */

    private void drawFrame() {
        Surface s = surface;
        if (s == null) return;
        Canvas c = null;
        try {
            c = s.lockHardwareCanvas();
            c.drawColor(0xFF00FF00);                    // chroma green, as the PC's pet-only mode
            PetPainter p = painter;
            if (p != null) {
                c.save();
                c.scale(w / (float) sw, h / (float) sh);
                try { p.paint(c); } finally { c.restore(); }
            }
        } catch (Exception e) {
            if (!finishing) abort(Tx.t("SR_E_DRAW", e.getMessage()));
        } finally {
            if (c != null) {
                try { s.unlockCanvasAndPost(c); } catch (Exception ignored) { }
            }
        }
    }

    /* ------------------------------------------------------------ worker threads */

    private void abort(String reason) {
        synchronized (muxLock) {
            if (abortReason == null) abortReason = reason;
            aborted = true;
            muxLock.notifyAll();
        }
        MAIN.post(() -> finish(reason));
    }

    /** a track's output format is known; the muxer starts once every track has one */
    private void onFormat(boolean video, MediaFormat f) {
        synchronized (muxLock) {
            try {
                if (video) videoTrack = muxer.addTrack(f); else audioTrack = muxer.addTrack(f);
                if (videoTrack >= 0 && (!audioOn || audioTrack >= 0) && !muxerStarted) {
                    muxer.start();
                    muxerStarted = true;
                    muxLock.notifyAll();
                }
            } catch (Exception e) {
                abort(Tx.t("SR_E_SAVE", e.getMessage()));
            }
        }
    }

    private boolean waitMuxer() {
        synchronized (muxLock) {
            while (!muxerStarted && !aborted) {
                try { muxLock.wait(100); } catch (InterruptedException e) { return false; }
            }
            return muxerStarted && !aborted;
        }
    }

    private void writeSample(boolean video, ByteBuffer buf, MediaCodec.BufferInfo bi) {
        buf.position(bi.offset);
        buf.limit(bi.offset + bi.size);
        synchronized (muxLock) {
            if (aborted || !muxerStarted) return;
            try {
                muxer.writeSampleData(video ? videoTrack : audioTrack, buf, bi);
            } catch (Exception e) {
                abort(Tx.t("SR_E_SAVE", e.getMessage()));
            }
        }
    }

    private void videoLoop() {
        MediaCodec.BufferInfo bi = new MediaCodec.BufferInfo();
        long base = Long.MIN_VALUE, last = -1;
        try {
            while (!aborted) {
                int idx = vcodec.dequeueOutputBuffer(bi, 10000);
                if (idx == MediaCodec.INFO_TRY_AGAIN_LATER) continue;
                if (idx == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED) {
                    onFormat(true, vcodec.getOutputFormat());
                    continue;
                }
                if (idx < 0) continue;
                ByteBuffer buf = vcodec.getOutputBuffer(idx);
                if ((bi.flags & MediaCodec.BUFFER_FLAG_CODEC_CONFIG) != 0) bi.size = 0;
                if (bi.size > 0 && buf != null && waitMuxer()) {
                    if (base == Long.MIN_VALUE) {
                        // encoder times are the monotonic clock; fall back to the first frame when they are not
                        long off = bi.presentationTimeUs - startUs;
                        base = (off >= 0 && off < 10_000_000L) ? startUs : bi.presentationTimeUs;
                    }
                    long pts = Math.max(0, bi.presentationTimeUs - base);
                    if (pts <= last) pts = last + 1;
                    last = pts;
                    bi.set(bi.offset, bi.size, pts, bi.flags);
                    writeSample(true, buf, bi);
                }
                boolean eos = (bi.flags & MediaCodec.BUFFER_FLAG_END_OF_STREAM) != 0;
                vcodec.releaseOutputBuffer(idx, false);
                if (eos) break;
            }
        } catch (Exception e) {
            if (!aborted) abort(Tx.t("SR_E_ENC", e.getMessage()));
        }
    }

    /* The sound track's clock is the samples queued (44.1 kHz from startUs). The capture gives nothing while nothing
       plays, so a gap of more than 100 ms behind the wall clock is filled with silence: the track always runs, the
       muxer starts, and the sound stays in step with the picture. Reads never block, so a stop is never held up. */
    private void audioLoop() {
        MediaCodec.BufferInfo bi = new MediaCodec.BufferInfo();
        byte[] pcm = new byte[4096];
        long[] st = {Long.MIN_VALUE, -1};          // [0] unused, [1] last written pts
        long queued = 0;                           // stereo frames queued so far
        long lastIn = -1;
        try {
            audioRecord.startRecording();
            while (!aborted && !audioStop) {
                int n = audioRecord.read(pcm, 0, pcm.length, AudioRecord.READ_NON_BLOCKING);
                if (n < 0) break;                  // the capture ended: finish the track
                if (n == 0) {
                    long due = (System.nanoTime() / 1000 - startUs) * SAMPLE_RATE / 1_000_000L;
                    if (due - queued < SAMPLE_RATE / 10) {
                        drainAudio(bi, st, false);
                        Thread.sleep(5);
                        continue;
                    }
                    java.util.Arrays.fill(pcm, (byte) 0);
                    n = pcm.length;
                }
                n -= n % 4;                        // whole 16-bit stereo frames
                if (n == 0) continue;
                int idx = acodec.dequeueInputBuffer(10000);
                if (idx >= 0) {
                    ByteBuffer in = acodec.getInputBuffer(idx);
                    in.clear();
                    in.put(pcm, 0, n);
                    long pts = queued * 1_000_000L / SAMPLE_RATE;
                    if (pts <= lastIn) pts = lastIn + 1;
                    lastIn = pts;
                    acodec.queueInputBuffer(idx, 0, n, pts, 0);
                    queued += n / 4;
                }
                drainAudio(bi, st, false);
            }
            // end of stream
            int idx = -1;
            for (int i = 0; i < 100 && idx < 0 && !aborted; i++) idx = acodec.dequeueInputBuffer(10000);
            if (idx >= 0) {
                long pts = Math.max(lastIn + 1, queued * 1_000_000L / SAMPLE_RATE);
                acodec.queueInputBuffer(idx, 0, 0, pts, MediaCodec.BUFFER_FLAG_END_OF_STREAM);
                drainAudio(bi, st, true);
            }
        } catch (Exception e) {
            if (!aborted) abort(Tx.t("SR_E_AENC", e.getMessage()));
        }
    }

    /** moves finished AAC frames to the muxer; with untilEos it blocks until the end of stream (at most about 5 s) */
    private void drainAudio(MediaCodec.BufferInfo bi, long[] st, boolean untilEos) {
        long deadline = SystemClock.elapsedRealtime() + 5000;
        while (!aborted) {
            int idx = acodec.dequeueOutputBuffer(bi, untilEos ? 10000 : 0);
            if (idx == MediaCodec.INFO_TRY_AGAIN_LATER) {
                if (!untilEos || SystemClock.elapsedRealtime() > deadline) return;
                continue;
            }
            if (idx == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED) {
                onFormat(false, acodec.getOutputFormat());
                continue;
            }
            if (idx < 0) continue;
            ByteBuffer buf = acodec.getOutputBuffer(idx);
            if ((bi.flags & MediaCodec.BUFFER_FLAG_CODEC_CONFIG) != 0) bi.size = 0;
            if (bi.size > 0 && buf != null && waitMuxer()) {
                long pts = Math.max(0, bi.presentationTimeUs);
                if (pts <= st[1]) pts = st[1] + 1;
                st[1] = pts;
                bi.set(bi.offset, bi.size, pts, bi.flags);
                writeSample(false, buf, bi);
            }
            boolean eos = (bi.flags & MediaCodec.BUFFER_FLAG_END_OF_STREAM) != 0;
            acodec.releaseOutputBuffer(idx, false);
            if (eos) return;
        }
    }

    /* ------------------------------------------------------------ stopping */

    /** main thread, once: error == null saves the recording, otherwise it is discarded and the reason shown */
    private void finish(String error) {
        if (finishing) return;
        finishing = true;
        MAIN.removeCallbacks(tick);
        if (vdisplay != null) { try { vdisplay.release(); } catch (Exception ignored) { } vdisplay = null; }
        if (projection != null && projectionCb != null) {
            try { projection.unregisterCallback(projectionCb); } catch (Exception ignored) { }
        }
        audioStop = true;
        String err = error;
        if (err == null && vcodec != null) {
            try { vcodec.signalEndOfInputStream(); } catch (Exception e) { err = Tx.t("SR_E_END", e.getMessage()); }
        }
        if (err != null) {
            synchronized (muxLock) {
                if (abortReason == null) abortReason = err;
                aborted = true;
                muxLock.notifyAll();
            }
        }
        final String fErr = err;
        new Thread(() -> teardown(fErr), "aimon-rec-finish").start();
    }

    /** worker thread: join the encoders, release everything in order, publish or delete the file */
    private void teardown(String err) {
        try { if (videoThread != null) videoThread.join(5000); } catch (InterruptedException ignored) { }
        try { if (audioThread != null) audioThread.join(5000); } catch (InterruptedException ignored) { }
        if ((videoThread != null && videoThread.isAlive()) || (audioThread != null && audioThread.isAlive())) {
            synchronized (muxLock) {
                if (abortReason == null) abortReason = Tx.t("SR_E_NOSTOP");
                aborted = true;
                muxLock.notifyAll();
            }
            if (videoThread != null) videoThread.interrupt();
            if (audioThread != null) audioThread.interrupt();
        }
        if (projection != null) { try { projection.stop(); } catch (Exception ignored) { } projection = null; }
        releaseAudio();
        releaseVideo();
        boolean started;
        synchronized (muxLock) { started = muxerStarted; }
        if (err == null && aborted) err = abortReason != null ? abortReason : Tx.t("SR_E_ABORT");
        if (err == null && !started) err = Tx.t("SR_E_EMPTY");
        if (muxer != null) {
            if (started) {
                try { muxer.stop(); } catch (Exception e) { if (err == null) err = Tx.t("SR_E_SAVE", e.getMessage()); }
            }
            try { muxer.release(); } catch (Exception ignored) { }
            muxer = null;
        }
        if (pfd != null) { try { pfd.close(); } catch (IOException ignored) { } pfd = null; }
        ContentResolver cr = getContentResolver();
        if (uri != null) {
            if (err == null) {
                try {
                    ContentValues cv = new ContentValues();
                    cv.put(MediaStore.Video.Media.IS_PENDING, 0);
                    cr.update(uri, cv, null, null);
                } catch (Exception e) {
                    err = Tx.t("SR_E_SAVE", e.getMessage());
                }
            }
            if (err != null) { try { cr.delete(uri, null, null); } catch (Exception ignored) { } }
        }
        final String fErr = err;
        final Uri saved = uri;
        MAIN.post(() -> done(fErr, saved));
    }

    /** main thread: tell the user, then end the service */
    private void done(String err, Uri saved) {
        stopForeground(STOP_FOREGROUND_REMOVE);
        if (err != null) {
            Toast.makeText(this, Tx.t("SR_FAILED", err), Toast.LENGTH_LONG).show();
        } else {
            Intent view = new Intent(Intent.ACTION_VIEW).setDataAndType(saved, "video/mp4")
                    .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_ACTIVITY_NEW_TASK);
            PendingIntent pi = PendingIntent.getActivity(this, 2, view, PendingIntent.FLAG_IMMUTABLE);
            Notification n = new Notification.Builder(this, CHANNEL)
                    .setSmallIcon(android.R.drawable.presence_video_online)
                    .setContentTitle(Tx.t("SR_SAVED_TITLE"))
                    .setContentText("Movies/Aimon/" + name)
                    .setContentIntent(pi)
                    .setAutoCancel(true)
                    .build();
            try {
                getSystemService(NotificationManager.class).notify(DONE_ID, n);
            } catch (Exception ignored) { }
            Toast.makeText(this, Tx.t("SR_SAVED"), Toast.LENGTH_LONG).show();
        }
        active = false;
        if (instance == this) instance = null;
        setRecording(false);
        stopSelf();
    }
}
