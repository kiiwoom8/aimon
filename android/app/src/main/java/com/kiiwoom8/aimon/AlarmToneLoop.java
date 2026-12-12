package com.kiiwoom8.aimon;

import android.media.AudioAttributes;
import android.media.AudioFormat;
import android.media.AudioTrack;
import android.os.Handler;
import android.os.Looper;

/** The custom alarm sound's ring: the decoded part is looped sample-exactly through a small streamed AudioTrack
 *  (about 200 ms), fed by one owned writer thread. A static buffer holding the whole part (up to 180 s, 34 MB) can fail in
 *  AudioFlinger's shared memory on some devices. Stop is a flag plus pause/flush (it frees a blocked write); the writer thread
 *  then leaves its loop and is the one that releases the track. `onDead` runs on the main thread when the voice fails while it
 *  was meant to play (the ring then falls back to the default sound). */
final class AlarmToneLoop {
    private static final int BUFFER_MS = 200;

    private final AudioTrack track;
    private final byte[] data;
    private final int chunk;
    private final Runnable onDead;
    private final Handler main = new Handler(Looper.getMainLooper());
    private volatile boolean stopped;
    private Thread writer;

    private AlarmToneLoop(AudioTrack track, byte[] data, int chunk, Runnable onDead) {
        this.track = track; this.data = data; this.chunk = chunk; this.onDead = onDead;
    }

    /** Build the stream (any thread). Throws when the device refuses the track. */
    static AlarmToneLoop create(AlarmToneDecode.Pcm pcm, Runnable onDead) throws java.io.IOException {
        int frameBytes = pcm.channels * 2;
        if (pcm.data.length < frameBytes || pcm.data.length % frameBytes != 0) throw new java.io.IOException("Invalid tone data");
        int channel = pcm.channels == 1 ? AudioFormat.CHANNEL_OUT_MONO : AudioFormat.CHANNEL_OUT_STEREO;
        int min = AudioTrack.getMinBufferSize(pcm.rate, channel, AudioFormat.ENCODING_PCM_16BIT);
        int wanted = (int) ((long) pcm.rate * BUFFER_MS / 1000) * frameBytes;
        int buffer = bufferBytes(min, wanted, frameBytes);
        AudioFormat format = new AudioFormat.Builder().setSampleRate(pcm.rate).setChannelMask(channel)
                .setEncoding(AudioFormat.ENCODING_PCM_16BIT).build();
        AudioAttributes attrs = new AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_ALARM)
                .setContentType(AudioAttributes.CONTENT_TYPE_MUSIC).build();
        AudioTrack t = new AudioTrack.Builder().setAudioAttributes(attrs).setAudioFormat(format)
                .setBufferSizeInBytes(buffer).setTransferMode(AudioTrack.MODE_STREAM).build();
        if (t.getState() != AudioTrack.STATE_INITIALIZED) { t.release(); throw new java.io.IOException("Cannot play selected tone"); }
        return new AlarmToneLoop(t, pcm.data, Math.max(frameBytes, buffer / 2 / frameBytes * frameBytes), onDead);
    }

    /** The buffer size: the larger of the device's minimum and the wanted ~200 ms, whole frames, never over 1 MiB. */
    static int bufferBytes(int min, int wanted, int frameBytes) {
        long size = Math.max(Math.max(0, min), wanted);
        size = Math.min(size, 1 << 20);
        size = size / frameBytes * frameBytes;
        return (int) Math.max(frameBytes, size);
    }

    /**
     * Fill `out[0..len)` with the loop's bytes from `pos` and return the next position. `len` and `pos` are whole frames and
     * `data.length` is too, so the part wraps exactly at its end and there is never a seam of a partial frame.
     */
    static int fill(byte[] data, int pos, byte[] out, int len) {
        int done = 0;
        while (done < len) {
            int n = Math.min(len - done, data.length - pos);
            System.arraycopy(data, pos, out, done, n);
            done += n;
            pos += n;
            if (pos >= data.length) pos = 0;
        }
        return pos;
    }

    /** Start the voice (main thread). Throws IllegalStateException when the track does not play. */
    void start(float volume) {
        track.setVolume(volume);
        track.play();
        if (track.getPlayState() != AudioTrack.PLAYSTATE_PLAYING) { stopped = true; track.release(); throw new IllegalStateException("Tone did not start"); }
        writer = new Thread(this::run, "aimon-alarm-tone-out");
        writer.setDaemon(true);
        writer.start();
    }

    void setVolume(float v) {
        if (stopped) return;
        try { track.setVolume(v); } catch (RuntimeException ignored) { /* released */ }
    }

    /** Stop and release from any thread: a flag, then pause and flush so a blocked write returns. The writer releases the track. */
    void stop() {
        if (stopped) return;
        stopped = true;
        try { track.pause(); track.flush(); } catch (RuntimeException ignored) { /* already gone */ }
        if (writer == null) { try { track.release(); } catch (RuntimeException ignored) { } }
    }

    private void run() {
        byte[] out = new byte[chunk];
        int pos = 0;
        boolean dead = false;
        try {
            while (!stopped) {
                pos = fill(data, pos, out, chunk);
                int off = 0;
                while (off < chunk && !stopped) {
                    int n = track.write(out, off, chunk - off);
                    if (n < 0) { dead = !stopped; break; }
                    if (n == 0) { try { Thread.sleep(5); } catch (InterruptedException e) { stopped = true; } }
                    off += n;
                }
                if (dead) break;
            }
        } catch (RuntimeException e) {
            dead = !stopped;
        }
        stopped = true;
        try { track.stop(); } catch (RuntimeException ignored) { }
        try { track.release(); } catch (RuntimeException ignored) { }
        if (dead && onDead != null) main.post(onDead);
    }
}
