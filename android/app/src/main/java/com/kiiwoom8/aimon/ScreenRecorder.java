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
import android.media.AudioTimestamp;
import android.media.MediaCodec;
import android.media.MediaCodecInfo;
import android.media.MediaFormat;
import android.media.MediaMuxer;
import android.media.MediaRecorder;
import android.media.audiofx.NoiseSuppressor;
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
import android.util.Log;
import android.util.DisplayMetrics;
import android.view.Surface;
import android.view.WindowManager;
import android.widget.Toast;

import org.json.JSONObject;

import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.text.SimpleDateFormat;
import java.util.ArrayList;
import java.util.Date;
import java.util.Locale;


/* Screen recording on the phone, the counterpart of the PC's recorder.c. Two modes: the whole screen (MediaProjection
   into an H.264 encoder) and Aimon only on a green background (no projection: the pet is drawn into the encoder's
   surface by the PetPainter TailmonService registers), and a third, 음성만: sound only, an .m4a in Music/Aimon.
   Sound (Kim 2026-12-12, F3) is the device's own sound (AudioPlaybackCapture) and/or the microphone, AAC at the module's
   bit rate, one mixed track or (record_tracks = split) two tracks. Every sound packet is placed on ONE clock (System.nanoTime
   at the start, the picture's too) by RecMix, the twin of the PC's recmix.h: gaps are exact zeros, a device clock that runs
   a little fast or slow is corrected one sample at a time, the sound ends where the clock does.
   The file is written straight into Movies/Aimon (Music/Aimon) through MediaStore. RecordActivity asks the user (mode
   choice, mic permission, the system's screen-capture consent) and then starts this foreground service with the result. */
public class ScreenRecorder extends Service {
    /** draws Aimon at her on-screen position (screen pixels) onto c; false when she is not shown now */
    interface PetPainter { boolean paint(Canvas c); }

    static final String ACTION_STOP = "com.kiiwoom8.aimon.RECORD_STOP";
    static final String EX_MODE = "mode", EX_FPS = "fps", EX_AUDIO = "audio", EX_CODE = "code", EX_DATA = "data";
    /** the microphone (0/1), its gain in dB, the AAC kbit/s, "mix" | "split", noise suppression (0/1): modules record_mic, ... */
    static final String EX_MIC = "mic", EX_MIC_GAIN = "micdb", EX_KBPS = "kbps", EX_TRACKS = "tracks", EX_NS = "ns";
    private static final int T_VIDEO = 0, T_AUDIO = 1, T_MIC = 2;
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
        // the voice keys (server/Code.js MODULE_DEFAULTS_): the microphone on, 0 dB, 192 kbit/s, one mixed track, no noise suppression
        c.startActivity(new Intent(c, RecordActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
                .putExtra(EX_MODE, mode).putExtra(EX_FPS, fps).putExtra(EX_AUDIO, audio).putExtra(Snip.EX_MENU, menu)
                .putExtra(EX_MIC, modules.optInt("record_mic", 1) == 1)
                .putExtra(EX_MIC_GAIN, Math.max(RecMix.GAIN_MIN, Math.min(RecMix.GAIN_MAX, modules.optInt("record_mic_gain", 0))))
                .putExtra(EX_KBPS, Math.max(96, Math.min(320, modules.optInt("record_audio_kbps", 192))))
                .putExtra(EX_TRACKS, "split".equals(modules.optString("record_tracks", "mix")) ? "split" : "mix")
                .putExtra(EX_NS, modules.optInt("record_mic_ns", 0) == 1));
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
    private boolean aimon, audioOnly, hasAudio, split, noiseOn;
    private int fps, w, h, sw, sh, dpi, kbps = 192, micDb;
    private long startUs;                         // the one clock: System.nanoTime (us) when the recording starts
    private volatile long stopUs;                 // and when it stops
    private String name = "", modeLabel = "";

    private MediaProjection projection;
    private MediaProjection.Callback projectionCb;
    private VirtualDisplay vdisplay;
    private MediaCodec vcodec, acodec, mcodec;   // acodec: the sound (the mix; the device's own sound when split); mcodec: the microphone when split
    private Surface surface;
    private AudioRecord sysRec, micRec;
    private NoiseSuppressor noise;
    private MediaMuxer muxer;
    private ParcelFileDescriptor pfd;
    private Uri uri;
    private Thread videoThread, audioThread;
    private long lastA = -1, lastM = -1;          // the sound thread's last written pts of acodec / mcodec

    private final Object muxLock = new Object();
    private boolean muxerStarted;                 // guarded by muxLock
    private final int[] track = {-1, -1, -1};     // muxer track of T_VIDEO / T_AUDIO / T_MIC; guarded by muxLock
    private final boolean[] want = new boolean[3]; // the tracks this recording has; set before the threads start
    /* samples that came before the muxer could start (it waits for every track's format; the first sound packets of a split
       recording come before the second track's): kept here and written in order when it starts. guarded by muxLock */
    private final ArrayList<Pending> pending = new ArrayList<>();
    private long pendingBytes;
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
        String m0 = in.getStringExtra(EX_MODE);
        aimon = "aimon".equals(m0);
        audioOnly = "audio".equals(m0);
        modeLabel = audioOnly ? Tx.t("SR_MODE_AUDIO") : aimon ? Tx.t("SR_MODE_AIMON") : Tx.t("SR_MODE_SCREEN");
        boolean hasProjection = in.hasExtra(EX_DATA);
        boolean micFgs = in.getBooleanExtra(EX_MIC, false)
                && checkSelfPermission(android.Manifest.permission.RECORD_AUDIO) == PackageManager.PERMISSION_GRANTED;
        // startForeground must come first: the service was started with startForegroundService
        try {
            startForegroundNow(hasProjection, micFgs);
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
    private void startForegroundNow(boolean hasProjection, boolean mic) {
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
        // the types this recording uses (the manifest declares mediaProjection|specialUse|microphone); the microphone one is
        // what lets Android 11+ keep the mic open for a service
        int type = 0;
        if (hasProjection) type |= ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PROJECTION;
        else if (Build.VERSION.SDK_INT >= 34) type |= ServiceInfo.FOREGROUND_SERVICE_TYPE_SPECIAL_USE;
        if (mic && Build.VERSION.SDK_INT >= 30) type |= ServiceInfo.FOREGROUND_SERVICE_TYPE_MICROPHONE;
        if (type != 0) startForeground(NOTE_ID, n, type); else startForeground(NOTE_ID, n);
    }

    /* ------------------------------------------------------------ setup */

    @SuppressWarnings("deprecation")
    private void begin(Intent in, boolean hasProjection) throws Exception {
        fps = Math.max(10, Math.min(60, in.getIntExtra(EX_FPS, 30)));
        boolean perm = checkSelfPermission(android.Manifest.permission.RECORD_AUDIO) == PackageManager.PERMISSION_GRANTED;
        boolean wantSys = in.getBooleanExtra(EX_AUDIO, false) && hasProjection && perm;   // the device's own sound needs the projection
        boolean wantMic = in.getBooleanExtra(EX_MIC, false) && perm;
        micDb = Math.max(RecMix.GAIN_MIN, Math.min(RecMix.GAIN_MAX, in.getIntExtra(EX_MIC_GAIN, 0)));
        kbps = Math.max(96, Math.min(320, in.getIntExtra(EX_KBPS, 192)));
        split = "split".equals(in.getStringExtra(EX_TRACKS));
        noiseOn = in.getBooleanExtra(EX_NS, false);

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

        // the file first, so a failure later has one row to delete
        name = "Aimon " + new SimpleDateFormat("yyyy-MM-dd HH.mm.ss", Locale.US).format(new Date()) + " " + modeLabel
                + (audioOnly ? ".m4a" : ".mp4");
        ContentResolver cr = getContentResolver();
        ContentValues cv = new ContentValues();
        cv.put(MediaStore.MediaColumns.DISPLAY_NAME, name);
        cv.put(MediaStore.MediaColumns.MIME_TYPE, audioOnly ? "audio/mp4" : "video/mp4");
        cv.put(MediaStore.MediaColumns.RELATIVE_PATH, audioOnly ? "Music/Aimon" : "Movies/Aimon");
        cv.put(MediaStore.MediaColumns.IS_PENDING, 1);
        uri = cr.insert(audioOnly ? MediaStore.Audio.Media.getContentUri(MediaStore.VOLUME_EXTERNAL_PRIMARY)
                : MediaStore.Video.Media.getContentUri(MediaStore.VOLUME_EXTERNAL_PRIMARY), cv);
        if (uri == null) throw new IOException(Tx.t("SR_E_FILE"));
        pfd = cr.openFileDescriptor(uri, "rw");   // MediaMuxer seeks back to write the index: read-write
        if (pfd == null) throw new IOException(Tx.t("SR_E_OPEN"));
        muxer = new MediaMuxer(pfd.getFileDescriptor(), MediaMuxer.OutputFormat.MUXER_OUTPUT_MPEG_4);

        if (!audioOnly) {
            // video encoder: the real screen size, long edge at most 1920 (1280 when the device refuses that)
            try {
                openVideo(1920);
            } catch (Exception e) {
                releaseVideo();
                openVideo(1280);
            }
            want[T_VIDEO] = true;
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

        if (wantSys) {
            try {
                openSystemSound();
            } catch (Exception e) {
                releaseAudio();
                Toast.makeText(this, Tx.t("SR_NOSOUND", e.getClass().getSimpleName()), Toast.LENGTH_SHORT).show();
            }
        }
        if (wantMic) {
            try {
                openMic();
            } catch (Exception e) {
                if (micRec != null) { try { micRec.release(); } catch (Exception ignored) { } micRec = null; }
                Toast.makeText(this, Tx.t("SR_NOMIC", e.getClass().getSimpleName()), Toast.LENGTH_SHORT).show();
            }
        }
        hasAudio = sysRec != null || micRec != null;
        if (audioOnly && !hasAudio) throw new IOException(Tx.t("SR_E_MIC"));   // 음성만 and no sound could be opened (the switches are checked by RecordActivity)
        if (hasAudio) {
            split = split && sysRec != null && micRec != null;     // two tracks only when there are two sounds
            acodec = openAac();
            if (split) mcodec = openAac();
            want[T_AUDIO] = true;
            want[T_MIC] = split;
        }

        // the clock starts now, after every slow step above: the picture's first frame and the sound's first packet are both later
        startUs = System.nanoTime() / 1000;
        if (!audioOnly) {
            videoThread = new Thread(this::videoLoop, "aimon-rec-video");
            videoThread.start();
        }
        if (hasAudio) {
            audioThread = new Thread(this::soundLoop, "aimon-rec-audio");
            audioThread.start();
        }

        if (aimon) {
            drawFrame();                      // at least one frame right away: the file is never empty
            MAIN.postDelayed(tick, Math.max(1, 1000 / fps));
        } else if (!audioOnly) {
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

    /** the device's own sound: stereo 16-bit at SAMPLE_RATE (a failure throws and the recording goes on without it) */
    @SuppressLint("MissingPermission")
    private void openSystemSound() throws IOException {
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
        sysRec = new AudioRecord.Builder()
                .setAudioFormat(af)
                .setBufferSizeInBytes(Math.max(16384, min * 2))
                .setAudioPlaybackCaptureConfig(cfg)
                .build();
        if (sysRec.getState() != AudioRecord.STATE_INITIALIZED) throw new IOException(Tx.t("SR_E_MIC"));
    }

    /** the phone's microphone (mono; RecMix puts it on both sides), with the system's noise suppression when the module asks and the device has it */
    @SuppressLint("MissingPermission")
    private void openMic() throws IOException {
        AudioFormat af = new AudioFormat.Builder()
                .setEncoding(AudioFormat.ENCODING_PCM_16BIT)
                .setSampleRate(SAMPLE_RATE)
                .setChannelMask(AudioFormat.CHANNEL_IN_MONO)
                .build();
        int min = AudioRecord.getMinBufferSize(SAMPLE_RATE, AudioFormat.CHANNEL_IN_MONO, AudioFormat.ENCODING_PCM_16BIT);
        micRec = new AudioRecord.Builder()
                .setAudioSource(MediaRecorder.AudioSource.MIC)
                .setAudioFormat(af)
                .setBufferSizeInBytes(Math.max(16384, min * 2))
                .build();
        if (micRec.getState() != AudioRecord.STATE_INITIALIZED) throw new IOException(Tx.t("SR_E_MIC"));
        if (noiseOn && NoiseSuppressor.isAvailable()) {
            try {
                noise = NoiseSuppressor.create(micRec.getAudioSessionId());
                if (noise != null) noise.setEnabled(true);
            } catch (Exception ignored) { }
        }
    }

    /** an AAC encoder for stereo 16-bit PCM at SAMPLE_RATE and the module's bit rate */
    private MediaCodec openAac() throws IOException {
        MediaFormat f = MediaFormat.createAudioFormat(MediaFormat.MIMETYPE_AUDIO_AAC, SAMPLE_RATE, 2);
        f.setInteger(MediaFormat.KEY_AAC_PROFILE, MediaCodecInfo.CodecProfileLevel.AACObjectLC);
        f.setInteger(MediaFormat.KEY_BIT_RATE, kbps * 1000);
        f.setInteger(MediaFormat.KEY_MAX_INPUT_SIZE, 16384);
        MediaCodec c = MediaCodec.createEncoderByType(MediaFormat.MIMETYPE_AUDIO_AAC);
        c.configure(f, null, null, MediaCodec.CONFIGURE_FLAG_ENCODE);
        c.start();
        return c;
    }

    private void releaseAudio() {
        if (noise != null) { try { noise.release(); } catch (Exception ignored) { } noise = null; }
        if (sysRec != null) {
            try { sysRec.stop(); } catch (Exception ignored) { }
            try { sysRec.release(); } catch (Exception ignored) { }
            sysRec = null;
        }
        if (micRec != null) {
            try { micRec.stop(); } catch (Exception ignored) { }
            try { micRec.release(); } catch (Exception ignored) { }
            micRec = null;
        }
        if (acodec != null) {
            try { acodec.stop(); } catch (Exception ignored) { }
            try { acodec.release(); } catch (Exception ignored) { }
            acodec = null;
        }
        if (mcodec != null) {
            try { mcodec.stop(); } catch (Exception ignored) { }
            try { mcodec.release(); } catch (Exception ignored) { }
            mcodec = null;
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

    private static final class Pending {
        final int kind;
        final byte[] data;
        final MediaCodec.BufferInfo bi = new MediaCodec.BufferInfo();
        Pending(int kind, byte[] data, MediaCodec.BufferInfo from) {
            this.kind = kind;
            this.data = data;
            bi.set(0, data.length, from.presentationTimeUs, from.flags);
        }
    }

    /** a track's output format is known; the muxer starts once every track has one, then the early samples are written */
    private void onFormat(int kind, MediaFormat f) {
        synchronized (muxLock) {
            try {
                track[kind] = muxer.addTrack(f);
                if (!muxerStarted && (!want[T_VIDEO] || track[T_VIDEO] >= 0) && (!want[T_AUDIO] || track[T_AUDIO] >= 0)
                        && (!want[T_MIC] || track[T_MIC] >= 0)) {
                    muxer.start();
                    muxerStarted = true;
                    for (Pending p : pending) muxer.writeSampleData(track[p.kind], ByteBuffer.wrap(p.data), p.bi);
                    pending.clear();
                    pendingBytes = 0;
                    muxLock.notifyAll();
                }
            } catch (Exception e) {
                abort(Tx.t("SR_E_SAVE", e.getMessage()));
            }
        }
    }

    private void writeSample(int kind, ByteBuffer buf, MediaCodec.BufferInfo bi) {
        buf.position(bi.offset);
        buf.limit(bi.offset + bi.size);
        synchronized (muxLock) {
            if (aborted) return;
            try {
                if (!muxerStarted) {
                    byte[] d = new byte[bi.size];
                    buf.get(d);
                    pending.add(new Pending(kind, d, bi));
                    pendingBytes += d.length;
                    if (pendingBytes > 48L * 1024 * 1024) abort(Tx.t("SR_E_SAVE", "no track format"));
                    return;
                }
                muxer.writeSampleData(track[kind], buf, bi);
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
                    onFormat(T_VIDEO, vcodec.getOutputFormat());
                    continue;
                }
                if (idx < 0) continue;
                ByteBuffer buf = vcodec.getOutputBuffer(idx);
                if ((bi.flags & MediaCodec.BUFFER_FLAG_CODEC_CONFIG) != 0) bi.size = 0;
                if (bi.size > 0 && buf != null) {
                    if (base == Long.MIN_VALUE) {
                        // encoder times are the monotonic clock; fall back to the first frame when they are not
                        long off = bi.presentationTimeUs - startUs;
                        base = (off >= 0 && off < 10_000_000L) ? startUs : bi.presentationTimeUs;
                    }
                    long pts = Math.max(0, bi.presentationTimeUs - base);
                    if (pts <= last) pts = last + 1;
                    last = pts;
                    bi.set(bi.offset, bi.size, pts, bi.flags);
                    writeSample(T_VIDEO, buf, bi);
                }
                boolean eos = (bi.flags & MediaCodec.BUFFER_FLAG_END_OF_STREAM) != 0;
                vcodec.releaseOutputBuffer(idx, false);
                if (eos) break;
            }
        } catch (Exception e) {
            if (!aborted) abort(Tx.t("SR_E_ENC", e.getMessage()));
        }
    }

    /* One sound source (the device's own sound, the microphone) on the one clock. poll() reads what the device has, never
       blocking (a stop is never held up), stamps the packet with the time of its first sample and RecMix.Clock.place puts it
       on this source's FIFO: zeros for a gap, a dropped or repeated sample for a clock that runs a little off, the head cut
       for a packet from before the start. The stamp is the device's own timestamp (AudioRecord.getTimestamp, the monotonic
       clock) when it has one that agrees with the read time within half a second, else the read time minus the packet's length. */
    private final class Src {
        final AudioRecord rec;
        final int channels;
        final RecMix.Fifo fifo = new RecMix.Fifo(SAMPLE_RATE * 3);
        final RecMix.Clock clock = new RecMix.Clock(SAMPLE_RATE);
        final byte[] raw;
        final short[] st = new short[SAMPLE_RATE * 2];
        final AudioTimestamp ts = new AudioTimestamp();
        long read;                       // frames read from the device so far
        boolean dead;                    // the device ended: the clock keeps the stream going in zeros

        Src(AudioRecord rec, int channels) {
            this.rec = rec;
            this.channels = channels;
            raw = new byte[SAMPLE_RATE * channels * 2 / 2];     // half a second at most per read: the FIFO holds three
        }

        void poll(long nowUs) {
            if (dead) return;
            int n = rec.read(raw, 0, raw.length, AudioRecord.READ_NON_BLOCKING);
            if (n < 0) { dead = true; return; }
            int frames = RecMix.convert(st, raw, n, channels);
            if (frames <= 0) return;
            long stampUs = nowUs - frames * 1_000_000L / SAMPLE_RATE;
            if (rec.getTimestamp(ts, AudioTimestamp.TIMEBASE_MONOTONIC) == AudioRecord.SUCCESS) {
                long devUs = (ts.nanoTime + (read - ts.framePosition) * 1_000_000_000L / SAMPLE_RATE) / 1000;
                if (Math.abs(devUs - stampUs) < 500_000L) stampUs = devUs;
            }
            read += frames;
            clock.place(fifo, (stampUs - startUs) * SAMPLE_RATE / 1_000_000L, st, 0, frames, false);
        }
    }

    private static final int CHUNK = 2048;   // frames the mixer hands the encoder at once (8 KB, within MAX_INPUT_SIZE)

    /* The sound thread: poll every source, keep each as long as the clock, mix what both have up to 100 ms behind the clock
       (so a stop can still cut the tail), feed the encoder(s); at the stop each stream is made exactly as long as the
       recording (RecMix.Clock.finish), then the end of stream. Presentation times are the frames fed / SAMPLE_RATE, so the
       muxer's sound times are the clock's and the sound stays in step with the picture for as long as it runs. */
    private void soundLoop() {
        Src sys = sysRec != null ? new Src(sysRec, 2) : null;
        Src mic = micRec != null ? new Src(micRec, 1) : null;
        float gain = RecMix.gainOf(micDb);
        MediaCodec.BufferInfo bi = new MediaCodec.BufferInfo();
        short[] a = new short[CHUNK * 2], b = new short[CHUNK * 2], o = new short[CHUNK * 2];
        long out = 0;
        try {
            if (sys != null) sys.rec.startRecording();
            if (mic != null) mic.rec.startRecording();
            while (!aborted) {
                boolean stopping = audioStop;
                long nowUs = System.nanoTime() / 1000;
                if (sys != null) sys.poll(nowUs);
                if (mic != null) mic.poll(nowUs);
                long nowFrames = (nowUs - startUs) * SAMPLE_RATE / 1_000_000L, limit;
                if (stopping) {
                    limit = Math.max(0, (stopUs - startUs) * SAMPLE_RATE / 1_000_000L);
                    if (sys != null) sys.clock.finish(sys.fifo, limit);
                    if (mic != null) mic.clock.finish(mic.fifo, limit);
                } else {
                    limit = nowFrames - SAMPLE_RATE / 10;
                    if (sys != null) sys.clock.idle(sys.fifo, nowFrames);
                    if (mic != null) mic.clock.idle(mic.fifo, nowFrames);
                }
                for (;;) {
                    int n = RecMix.ready(sys != null ? sys.fifo : null, mic != null ? mic.fifo : null);
                    n = (int) Math.min(Math.min(n, CHUNK), limit - out);
                    if (n <= 0) break;
                    if (sys != null) sys.fifo.pop(a, n);
                    if (mic != null) mic.fifo.pop(b, n);
                    long pts = out * 1_000_000L / SAMPLE_RATE;
                    if (mcodec != null) {            // split: the device's sound as it is, the microphone with its gain
                        feed(acodec, T_AUDIO, a, n, pts, bi);
                        RecMix.mix(o, null, b, n, gain, false);
                        feed(mcodec, T_MIC, o, n, pts, bi);
                    } else {
                        RecMix.mix(o, sys != null ? a : null, mic != null ? b : null, n, gain, sys != null && mic != null);
                        feed(acodec, T_AUDIO, o, n, pts, bi);
                    }
                    out += n;
                }
                drain(acodec, T_AUDIO, false, bi);
                if (mcodec != null) drain(mcodec, T_MIC, false, bi);
                if (stopping) break;
                Thread.sleep(5);
            }
            if (!aborted) {
                long pts = out * 1_000_000L / SAMPLE_RATE;
                endOfStream(acodec, T_AUDIO, pts, bi);
                if (mcodec != null) endOfStream(mcodec, T_MIC, pts, bi);
            }
            Log.i("AimonRec", "sound " + out + " frames; system " + stats(sys) + "; mic " + stats(mic));
        } catch (Exception e) {
            if (!aborted) abort(Tx.t("SR_E_AENC", e.getMessage()));
        }
    }

    private static String stats(Src s) {
        return s == null ? "off" : "zeros " + s.clock.padTotal + ", dups " + s.clock.dups + ", drops " + s.clock.drops + ", cut " + s.clock.cut;
    }

    /** n stereo frames to the encoder at presentation time pts (us); waits (draining) while it has no input buffer free */
    private void feed(MediaCodec c, int kind, short[] pcm, int n, long pts, MediaCodec.BufferInfo bi) {
        int off = 0;
        for (int tries = 0; off < n && !aborted; tries++) {
            int idx = c.dequeueInputBuffer(10000);
            if (idx < 0) {
                drain(c, kind, false, bi);
                if (tries > 500) abort(Tx.t("SR_E_AENC", "encoder stuck"));
                continue;
            }
            ByteBuffer in = c.getInputBuffer(idx);
            in.clear();
            int k = Math.min(n - off, in.capacity() / 4);
            in.order(ByteOrder.LITTLE_ENDIAN).asShortBuffer().put(pcm, off * 2, k * 2);
            c.queueInputBuffer(idx, 0, k * 4, pts + off * 1_000_000L / SAMPLE_RATE, 0);
            off += k;
            tries = 0;
        }
    }

    private void endOfStream(MediaCodec c, int kind, long pts, MediaCodec.BufferInfo bi) {
        int idx = -1;
        for (int i = 0; i < 100 && idx < 0 && !aborted; i++) {
            idx = c.dequeueInputBuffer(10000);
            if (idx < 0) drain(c, kind, false, bi);
        }
        if (idx < 0) return;
        c.queueInputBuffer(idx, 0, 0, pts, MediaCodec.BUFFER_FLAG_END_OF_STREAM);
        drain(c, kind, true, bi);
    }

    /** moves finished AAC frames to the muxer; with untilEos it blocks until the end of stream (at most about 5 s) */
    private void drain(MediaCodec c, int kind, boolean untilEos, MediaCodec.BufferInfo bi) {
        long deadline = SystemClock.elapsedRealtime() + 5000;
        while (!aborted) {
            int idx = c.dequeueOutputBuffer(bi, untilEos ? 10000 : 0);
            if (idx == MediaCodec.INFO_TRY_AGAIN_LATER) {
                if (!untilEos || SystemClock.elapsedRealtime() > deadline) return;
                continue;
            }
            if (idx == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED) {
                onFormat(kind, c.getOutputFormat());
                continue;
            }
            if (idx < 0) continue;
            ByteBuffer buf = c.getOutputBuffer(idx);
            if ((bi.flags & MediaCodec.BUFFER_FLAG_CODEC_CONFIG) != 0) bi.size = 0;
            if (bi.size > 0 && buf != null) {
                long last = kind == T_MIC ? lastM : lastA;
                long pts = Math.max(0, bi.presentationTimeUs);
                if (pts <= last) pts = last + 1;
                if (kind == T_MIC) lastM = pts; else lastA = pts;
                bi.set(bi.offset, bi.size, pts, bi.flags);
                writeSample(kind, buf, bi);
            }
            boolean eos = (bi.flags & MediaCodec.BUFFER_FLAG_END_OF_STREAM) != 0;
            c.releaseOutputBuffer(idx, false);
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
        stopUs = System.nanoTime() / 1000;      // the sound ends here; set before audioStop so the sound thread reads it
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
        synchronized (muxLock) { pending.clear(); pendingBytes = 0; }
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
                    cv.put(MediaStore.MediaColumns.IS_PENDING, 0);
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
            Intent view = new Intent(Intent.ACTION_VIEW).setDataAndType(saved, audioOnly ? "audio/mp4" : "video/mp4")
                    .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_ACTIVITY_NEW_TASK);
            PendingIntent pi = PendingIntent.getActivity(this, 2, view, PendingIntent.FLAG_IMMUTABLE);
            Notification n = new Notification.Builder(this, CHANNEL)
                    .setSmallIcon(android.R.drawable.presence_video_online)
                    .setContentTitle(Tx.t("SR_SAVED_TITLE"))
                    .setContentText((audioOnly ? "Music/Aimon/" : "Movies/Aimon/") + name)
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
