// recmix.h - the sound path of a recording, without a single Windows call (recorder.c uses it;
// tools/recorder_test.c proves it on synthetic streams). The Java twin is RecMix.java.
//
// One clock. The video's clock is the QPC at its first frame (t0). Every sound stream (the PC's
// loopback, the microphone) is a run of packets the device stamped with the QPC of their first
// sample; RmClock puts each packet at (stamp - t0) * rate on one timeline of 48 kHz (or 44.1 kHz)
// frames, so the sample count IS the time:
//   - a gap (nothing played, DATA_DISCONTINUITY, a late start) is filled with exact zeros;
//   - a small difference between the stamp and the count (the device's clock runs a little fast or
//     slow against QPC) is corrected one sample at a time, once it passes RM_DRIFT_MS: a sample
//     is dropped or repeated, so the pitch moves 0.2 % at most for a moment and nothing clicks;
//   - a packet from before the first frame is cut.
// The mixer takes equal runs from the system and the microphone FIFOs, adds the microphone with
// its gain, and soft-limits the sum (no hard clipping): 16-bit stereo in, 16-bit stereo out.
#ifndef AIMON_RECMIX_H
#define AIMON_RECMIX_H

#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define RM_DRIFT_MS 5          // a stream may be this far from the clock before one sample is moved
#define RM_GAP_MS 20           // further than this the packet's place is exact: zeros fill, or the head is cut
#define RM_MAX_PAD_S 60        // the longest silence put in at once
#define RM_GAIN_MIN (-12)
#define RM_GAIN_MAX 24

// ---------------------------------------------------------------------------
// FIFO of stereo frames (16-bit, interleaved)

typedef struct {
    int16_t *buf;
    size_t cap, head, count;   // frames; head = the next to read
} RmFifo;

static inline int rm_fifo_init(RmFifo *f, size_t cap_frames)
{
    f->buf = (int16_t *)calloc(cap_frames, 4);
    f->cap = f->buf ? cap_frames : 0;
    f->head = f->count = 0;
    return f->buf != NULL;
}

static inline void rm_fifo_free(RmFifo *f)
{
    free(f->buf);
    f->buf = NULL;
    f->cap = f->head = f->count = 0;
}

// Appends n frames (src NULL = zeros); returns how many fit.
static inline size_t rm_fifo_push(RmFifo *f, const int16_t *src, size_t n)
{
    size_t room = f->cap - f->count, i;
    if (n > room) n = room;
    for (i = 0; i < n; ++i) {
        size_t at = (f->head + f->count + i) % f->cap;
        f->buf[at * 2] = src ? src[i * 2] : 0;
        f->buf[at * 2 + 1] = src ? src[i * 2 + 1] : 0;
    }
    f->count += n;
    return n;
}

// Removes n frames from the front into dst (dst NULL = just drop them); returns how many there were.
static inline size_t rm_fifo_pop(RmFifo *f, int16_t *dst, size_t n)
{
    size_t i;
    if (n > f->count) n = f->count;
    for (i = 0; i < n; ++i) {
        size_t at = (f->head + i) % f->cap;
        if (dst) {
            dst[i * 2] = f->buf[at * 2];
            dst[i * 2 + 1] = f->buf[at * 2 + 1];
        }
    }
    f->head = (f->head + n) % f->cap;
    f->count -= n;
    return n;
}

// Cuts n frames off the end (the stop: the sound ends where the video does).
static inline void rm_fifo_cut_tail(RmFifo *f, size_t n)
{
    f->count -= n < f->count ? n : f->count;
}

static inline void rm_fifo_last(const RmFifo *f, int16_t out[2])
{
    if (f->count) {
        size_t at = (f->head + f->count - 1) % f->cap;
        out[0] = f->buf[at * 2];
        out[1] = f->buf[at * 2 + 1];
    } else {
        out[0] = out[1] = 0;
    }
}

// ---------------------------------------------------------------------------
// Samples

// A device frame -> stereo 16-bit. block = bytes a frame; mono goes to both sides, more than two
// channels keep the first two. silent: the device said the packet is silence.
static inline void rm_convert(int16_t *dst, const uint8_t *src, size_t frames, int channels, int block, int is_float,
                              int silent)
{
    size_t i;
    int c;
    for (i = 0; i < frames; ++i) {
        const uint8_t *fr = src + i * (size_t)block;
        for (c = 0; c < 2; ++c) {
            int ch = c < channels ? c : 0;
            int v;
            if (silent) {
                v = 0;
            } else if (is_float) {
                float x;
                memcpy(&x, fr + ch * 4, 4);
                if (x > 1.0f) x = 1.0f;
                if (x < -1.0f) x = -1.0f;
                v = (int)(x * 32767.0f);
            } else {
                int16_t s;
                memcpy(&s, fr + ch * 2, 2);
                v = s;
            }
            dst[i * 2 + c] = (int16_t)v;
        }
    }
}

static inline float rm_gain_of(int db)
{
    if (db < RM_GAIN_MIN) db = RM_GAIN_MIN;
    if (db > RM_GAIN_MAX) db = RM_GAIN_MAX;
    return powf(10.0f, (float)db / 20.0f);
}

// A soft knee: below 0.8 of full scale the sound is untouched, above it bends towards 1.0 and never
// reaches it, so two loud sources add without the flat tops of hard clipping. x is in -inf..inf.
static inline float rm_soft(float x)
{
    const float knee = 0.8f;
    float a = x < 0 ? -x : x, y;
    if (a <= knee) return x;
    a = (a - knee) / (1.0f - knee);
    y = knee + (1.0f - knee) * (a / (1.0f + a));
    return x < 0 ? -y : y;
}

static inline int16_t rm_s16(float x)   // x in full-scale units (1.0 = 32767)
{
    int v;
    if (x > 1.0f) x = 1.0f;
    if (x < -1.0f) x = -1.0f;
    v = (int)lrintf(x * 32767.0f);
    return (int16_t)v;
}

// n frames of system + mic*gain -> out. soft: through rm_soft (a mix); otherwise only a clamp, so a
// system sound alone comes through unchanged.
static inline void rm_mix(int16_t *out, const int16_t *sys, const int16_t *mic, size_t n, float mic_gain, int soft)
{
    size_t i;
    for (i = 0; i < n * 2; ++i) {
        float x = (sys ? sys[i] : 0) / 32767.0f + (mic ? mic[i] * mic_gain / 32767.0f : 0.0f);
        out[i] = rm_s16(soft ? rm_soft(x) : x);
    }
}

// ---------------------------------------------------------------------------
// The clock of one stream

typedef struct {
    int rate;
    int64_t pos;               // frames this stream has put on the timeline
    int started;               // a packet has come
    int64_t pad_total, dups, drops, cut;   // what the clock did (the test and the log read them)
} RmClock;

static inline void rm_clock_init(RmClock *c, int rate)
{
    memset(c, 0, sizeof(*c));
    c->rate = rate;
}

// A packet of `count` frames the device stamped to begin at `at` (frames since the first video frame)
// goes onto fifo: zeros first when it begins later than the count, its head cut when it begins
// earlier, one sample repeated or dropped for a small difference. `discont`: the device marks a gap,
// so the place is exact whatever its size. Returns the frames pushed from src (fewer than count when cut).
static inline size_t rm_place(RmClock *c, RmFifo *f, int64_t at, const int16_t *src, size_t count, int discont)
{
    int64_t d = at - c->pos;
    int64_t gap = (int64_t)c->rate * RM_GAP_MS / 1000, tol = (int64_t)c->rate * RM_DRIFT_MS / 1000;
    int64_t cap = (int64_t)c->rate * RM_MAX_PAD_S;
    size_t skip = 0, pushed;
    int drop = 0, dup = 0;
    if (!c->started || discont || d > gap || d < -gap) {
        if (d > 0) {
            int64_t pad = d < cap ? d : cap;
            c->pos += (int64_t)rm_fifo_push(f, NULL, (size_t)pad);
            c->pad_total += pad;
        } else if (d < 0) {
            skip = (size_t)(-d) < count ? (size_t)(-d) : count;
            c->cut += (int64_t)skip;
        }
    } else if (d > tol) {
        dup = 1;
    } else if (d < -tol) {
        drop = 1;
    }
    c->started = 1;
    if (dup) {
        int16_t last[2];
        rm_fifo_last(f, last);
        c->pos += (int64_t)rm_fifo_push(f, last, 1);
        ++c->dups;
    }
    if (drop && count > 0) {
        skip = 1;
        ++c->drops;
    }
    pushed = rm_fifo_push(f, src ? src + skip * 2 : NULL, count - skip);
    c->pos += (int64_t)pushed;
    return pushed;
}

// Nothing came: keep the stream as long as the clock (minus a margin the packets are never later
// than), so the mixer is never held up by a stream that has nothing to say. now = frames since t0.
static inline void rm_idle(RmClock *c, RmFifo *f, int64_t now)
{
    int64_t margin = c->rate / 10, behind = now - c->pos;
    int64_t cap = (int64_t)c->rate * RM_MAX_PAD_S;
    if (behind > c->rate / 5 && behind < cap) {
        int64_t pad = behind - margin;
        c->pos += (int64_t)rm_fifo_push(f, NULL, (size_t)pad);
        c->pad_total += pad;
    }
}

// The end: the stream is exactly `end` frames long (zeros added, or the surplus cut off the tail).
static inline void rm_finish(RmClock *c, RmFifo *f, int64_t end)
{
    if (c->pos < end) {
        c->pos += (int64_t)rm_fifo_push(f, NULL, (size_t)(end - c->pos));
    } else if (c->pos > end) {
        size_t cut = (size_t)(c->pos - end);
        if (cut > f->count) cut = f->count;
        rm_fifo_cut_tail(f, cut);
        c->pos -= (int64_t)cut;
    }
}

// Frames of both FIFOs the mixer may take now (the shorter one; a stream that is off is skipped).
static inline size_t rm_ready(const RmFifo *sys, const RmFifo *mic)
{
    if (sys && mic) return sys->count < mic->count ? sys->count : mic->count;
    if (sys) return sys->count;
    return mic ? mic->count : 0;
}

#endif
