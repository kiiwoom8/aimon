package com.kiiwoom8.aimon;

import android.media.AudioFormat;
import android.media.MediaCodec;
import android.media.MediaExtractor;
import android.media.MediaFormat;
import android.os.SystemClock;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.IOException;
import java.nio.ByteBuffer;

/** Decodes one selected alarm segment off the UI thread. No network or account access. */
final class AlarmToneDecode {
    private static final int MAX_BYTES = 72 * 1024 * 1024;
    private static final long MAX_WORK_MS = 30000L;

    static final class Pcm {
        final byte[] data;
        final int rate, channels;
        Pcm(byte[] data, int rate, int channels) { this.data = data; this.rate = rate; this.channels = channels; }
    }

    /** Clamp to the current output packet before multiplying time by the sample rate. */
    static int frameAt(long targetUs, long packetUs, int frames, int rate) {
        if (targetUs <= packetUs) return 0;
        long delta;
        try { delta = Math.subtractExact(targetUs, packetUs); }
        catch (ArithmeticException e) { return frames; }
        long packetDuration = (frames * 1000000L + rate - 1) / rate;
        if (delta >= packetDuration) return frames;
        return (int) Math.min((long) frames, (delta * rate + 999999L) / 1000000L);
    }

    static Pcm decode(File file, long startMs, long endMs) throws IOException {
        if (file == null || startMs < 0 || endMs <= startMs || endMs > Long.MAX_VALUE / 100000L || endMs - startMs > 180000L) throw new IOException("Invalid audio segment");
        MediaExtractor extractor = new MediaExtractor();
        MediaCodec codec = null;
        try {
            extractor.setDataSource(file.getAbsolutePath());
            MediaFormat input = null;
            for (int i = 0; i < extractor.getTrackCount(); i++) {
                MediaFormat f = extractor.getTrackFormat(i);
                String mime = f.getString(MediaFormat.KEY_MIME);
                if (mime != null && mime.startsWith("audio/")) { extractor.selectTrack(i); input = f; break; }
            }
            if (input == null) throw new IOException("No audio track");
            codec = MediaCodec.createDecoderByType(input.getString(MediaFormat.KEY_MIME));
            codec.configure(input, null, null, 0);
            codec.start();
            extractor.seekTo(startMs * 1000L, MediaExtractor.SEEK_TO_PREVIOUS_SYNC);
            ByteArrayOutputStream pcm = new ByteArrayOutputStream();
            MediaCodec.BufferInfo info = new MediaCodec.BufferInfo();
            boolean inputEnd = false, outputEnd = false;
            int rate = 0, channels = 0;
            long deadline = SystemClock.elapsedRealtime() + MAX_WORK_MS;
            while (!outputEnd) {
                if (Thread.currentThread().isInterrupted() || SystemClock.elapsedRealtime() > deadline) throw new IOException("Audio decoding interrupted or timed out");
                if (!inputEnd) {
                    int index = codec.dequeueInputBuffer(10000);
                    if (index >= 0) {
                        ByteBuffer b = codec.getInputBuffer(index);
                        if (b == null) throw new IOException("Decoder input unavailable");
                        b.clear();
                        long time = extractor.getSampleTime();
                        int n = time < 0 || time >= endMs * 1000L ? -1 : extractor.readSampleData(b, 0);
                        if (n < 0) {
                            codec.queueInputBuffer(index, 0, 0, 0, MediaCodec.BUFFER_FLAG_END_OF_STREAM);
                            inputEnd = true;
                        } else {
                            codec.queueInputBuffer(index, 0, n, time, 0);
                            extractor.advance();
                        }
                    }
                }
                int index = codec.dequeueOutputBuffer(info, 10000);
                if (index == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED) {
                    MediaFormat out = codec.getOutputFormat();
                    int r = out.getInteger(MediaFormat.KEY_SAMPLE_RATE), c = out.getInteger(MediaFormat.KEY_CHANNEL_COUNT);
                    if (r <= 0 || r > 96000 || (c != 1 && c != 2) || (rate != 0 && (rate != r || channels != c))) throw new IOException("Unsupported audio format");
                    if (out.containsKey(MediaFormat.KEY_PCM_ENCODING) && out.getInteger(MediaFormat.KEY_PCM_ENCODING) != AudioFormat.ENCODING_PCM_16BIT) throw new IOException("Unsupported PCM encoding");
                    rate = r; channels = c;
                } else if (index >= 0) {
                    if (info.size > 0 && (info.flags & MediaCodec.BUFFER_FLAG_CODEC_CONFIG) == 0) {
                        if (rate == 0 || channels == 0) throw new IOException("Missing decoded audio format");
                        ByteBuffer out = codec.getOutputBuffer(index);
                        if (out == null) throw new IOException("Decoder output unavailable");
                        int frameBytes = channels * 2, frames = info.size / frameBytes;
                        int first = frameAt(startMs * 1000L, info.presentationTimeUs, frames, rate);
                        int last = frameAt(endMs * 1000L, info.presentationTimeUs, frames, rate);
                        int len = Math.max(0, last - first) * frameBytes;
                        if ((long) pcm.size() + len > MAX_BYTES) throw new IOException("Audio segment too large");
                        byte[] copy = new byte[len];
                        out.position(info.offset + first * frameBytes);
                        out.get(copy);
                        pcm.write(copy);
                    }
                    outputEnd = (info.flags & MediaCodec.BUFFER_FLAG_END_OF_STREAM) != 0;
                    codec.releaseOutputBuffer(index, false);
                }
            }
            if (pcm.size() == 0) throw new IOException("Selected audio is empty");
            return new Pcm(pcm.toByteArray(), rate, channels);
        } catch (IllegalArgumentException | IllegalStateException e) {
            throw new IOException("Cannot decode audio", e);
        } finally {
            if (codec != null) { try { codec.stop(); } catch (RuntimeException ignored) { } codec.release(); }
            extractor.release();
        }
    }
}
