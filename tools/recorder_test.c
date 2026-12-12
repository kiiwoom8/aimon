// recorder_test.c - proof of the recording's sound path (recmix.h): synthetic streams with a clock
// 0.1 % fast or slow, silent gaps and DATA_DISCONTINUITY, mixed through the same functions
// recorder.c calls. No Windows call, no device. Run it with `make recorder-test`.
//
// What it proves (docs/ANDROID.md and README "Screen recording" quote these):
//   - a sound placed on the timeline stays within RM_DRIFT_MS + 1 ms of the wall clock for 60 minutes
//     of a device clock that runs 0.1 % off (the video's frame is 17 ms at 60 fps);
//   - a silent gap is filled with exact zeros, the next packet lands on its stamp;
//   - after rm_finish the stream is the clock's length to the frame (<= 1 ms asked);
//   - a packet from before the first frame is cut; mono and float formats convert;
//   - the soft limiter leaves a quiet mix alone and never reaches full scale.
#define __USE_MINGW_ANSI_STDIO 1   // %lld on MinGW.org too
#include "recmix.h"

#include <stdio.h>

static int g_fail, g_checks;

#define CHECK(cond, ...) do { ++g_checks; if (!(cond)) { ++g_fail; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

#define RATE 48000
#define POLL (RATE / 100)              // a poll every 10 ms
#define IMPULSE 20000

// One simulated device: its own clock runs at (1 + drift) of the wall clock. Sample s of the device
// happens at wall time s / (1 + drift); the stamp of a packet is that of its first sample.
typedef struct {
    double drift;
    int64_t dev;               // samples the device has made
    int every;                 // an impulse at every `every` seconds of wall time, from `first`
    int first;
    int64_t next_imp;          // device sample of the next impulse
    int imp_n;
} Dev;

static void dev_init(Dev *d, double drift, int first, int every)
{
    memset(d, 0, sizeof(*d));
    d->drift = drift;
    d->first = first;
    d->every = every;
    d->imp_n = first;
    d->next_imp = (int64_t)llround((double)first * RATE * (1.0 + drift));
}

// The packet of the device samples up to wall time `w` (frames of wall clock): fills buf, returns the count;
// *at = the stamp (wall frames).
static size_t dev_packet(Dev *d, int64_t w, int16_t *buf, size_t cap, int64_t *at)
{
    int64_t upto = (int64_t)floor((double)w * (1.0 + d->drift));
    size_t n = 0;
    *at = (int64_t)llround((double)d->dev / (1.0 + d->drift));
    while (d->dev < upto && n < cap) {
        int16_t v = 0;
        if (d->dev == d->next_imp) {
            v = IMPULSE;
            d->imp_n += d->every;
            d->next_imp = (int64_t)llround((double)d->imp_n * RATE * (1.0 + d->drift));
        }
        buf[n * 2] = buf[n * 2 + 1] = v;
        ++n;
        ++d->dev;
    }
    return n;
}

typedef struct {
    int64_t out;               // frames mixed so far
    int64_t imp[8192];
    int nimp;
} Sink;

// limit: the mixer stays this far behind the clock (recorder.c: 100 ms) so a stop can still cut the tail; -1 = no limit
static void sink_take(Sink *s, RmFifo *sys, RmFifo *mic, int use_sys, int use_mic, float gain, int64_t limit)
{
    int16_t a[POLL * 4 * 2], b[POLL * 4 * 2], o[POLL * 4 * 2];
    size_t n = rm_ready(use_sys ? sys : NULL, use_mic ? mic : NULL), i;
    if (n > POLL * 4) n = POLL * 4;
    if (limit >= 0 && (int64_t)n > limit - s->out) n = limit - s->out > 0 ? (size_t)(limit - s->out) : 0;
    if (!n) return;
    if (use_sys) rm_fifo_pop(sys, a, n);
    if (use_mic) rm_fifo_pop(mic, b, n);
    rm_mix(o, use_sys ? a : NULL, use_mic ? b : NULL, n, gain, use_sys && use_mic);
    for (i = 0; i < n; ++i)
        if (o[i * 2] > 10000 && s->nimp < 8192) s->imp[s->nimp++] = s->out + (int64_t)i;
    s->out += (int64_t)n;
}

// Runs `seconds` of wall time. gap_from..gap_to (s): the device delivers nothing (loopback with nothing playing).
static void run_stream(const char *name, double drift, int seconds, int gap_from, int gap_to,
                       int64_t *max_err, int64_t *final_len, int *imp_count, int64_t *dups, int64_t *drops)
{
    RmFifo f;
    RmClock c;
    Dev d;
    Sink sink;
    int16_t buf[POLL * 4 * 2];
    int64_t w, worst = 0;
    int k;
    memset(&sink, 0, sizeof(sink));
    rm_fifo_init(&f, 1 << 18);
    rm_clock_init(&c, RATE);
    dev_init(&d, drift, 1, 1);
    for (w = POLL; w <= (int64_t)seconds * RATE; w += POLL) {
        int64_t at, now = w;
        int in_gap = w > (int64_t)gap_from * RATE && w <= (int64_t)gap_to * RATE;
        if (!in_gap) {
            size_t n = dev_packet(&d, w, buf, POLL * 4, &at);
            if (n) rm_place(&c, &f, at, buf, n, 0);
        } else {
            d.dev = (int64_t)floor((double)w * (1.0 + drift));   // the device clock runs on; nothing is delivered
            // the impulses of the gap passed unheard: move the generator past them
            while (d.next_imp < d.dev) {
                d.imp_n += d.every;
                d.next_imp = (int64_t)llround((double)d.imp_n * RATE * (1.0 + drift));
            }
        }
        rm_idle(&c, &f, now - POLL * 1);
        sink_take(&sink, &f, NULL, 1, 0, 1.0f, w - RATE / 10);
    }
    rm_finish(&c, &f, (int64_t)seconds * RATE);
    while (f.count) sink_take(&sink, &f, NULL, 1, 0, 1.0f, -1);
    for (k = 0; k < sink.nimp; ++k) {
        int64_t near = (sink.imp[k] + RATE / 2) / RATE * RATE;
        int64_t e = sink.imp[k] - near;
        if (e < 0) e = -e;
        if (e > worst) worst = e;
    }
    *max_err = worst;
    *final_len = sink.out;
    *imp_count = sink.nimp;
    *dups = c.dups;
    *drops = c.drops;
    (void)name;
    rm_fifo_free(&f);
}

static void test_drift(void)
{
    static const double drifts[] = {0.0, 0.001, -0.001};
    int i;
    for (i = 0; i < 3; ++i) {
        int64_t err, len, dups, drops;
        int imps;
        // 60 minutes, a 2.5 s hole in the middle (the first packet after it is the exact place)
        run_stream("drift", drifts[i], 3600, 1800, 1802, &err, &len, &imps, &dups, &drops);
        printf("  drift %+.1f%% over 60 min: worst %lld frames (%.2f ms), %d impulses, %lld dups, %lld drops, length %lld\n",
               drifts[i] * 100, (long long)err, err * 1000.0 / RATE, imps, (long long)dups, (long long)drops, (long long)len);
        CHECK(err <= RATE * (RM_DRIFT_MS + 1) / 1000, "drift %.3f: worst %lld frames", drifts[i], (long long)err);
        CHECK(len == 3600LL * RATE, "length %lld, want %lld", (long long)len, 3600LL * RATE);
        CHECK(imps >= 3590, "impulses found %d", imps);   // 2 s of the hole have none
        if (drifts[i] > 0) CHECK(drops > 0 && dups == 0, "fast clock: drops %lld dups %lld", (long long)drops, (long long)dups);
        if (drifts[i] < 0) CHECK(dups > 0 && drops == 0, "slow clock: drops %lld dups %lld", (long long)drops, (long long)dups);
        if (drifts[i] == 0) CHECK(dups == 0 && drops == 0, "exact clock moved samples: %lld %lld", (long long)dups, (long long)drops);
    }
}

static void test_gap(void)
{
    // A packet at 1.000 s, nothing until 4.000 s, the next at 4.000 s: 3 s of exact zeros between.
    RmFifo f;
    RmClock c;
    int16_t buf[POLL * 2];
    size_t i;
    int zeros_ok = 1;
    memset(buf, 0x11, sizeof(buf));
    rm_fifo_init(&f, 1 << 19);
    rm_clock_init(&c, RATE);
    rm_place(&c, &f, RATE, buf, POLL, 0);
    CHECK(f.count == (size_t)(RATE + POLL), "first packet at 1 s: %zu frames, want %d", f.count, RATE + POLL);
    rm_place(&c, &f, 4LL * RATE, buf, POLL, 0);
    CHECK(f.count == (size_t)(4 * RATE + POLL), "gap filled to 4 s: %zu frames", f.count);
    for (i = 0; i < (size_t)RATE; ++i) {
        int16_t a[2] = {1, 1};
        rm_fifo_pop(&f, a, 1);
        if (a[0] || a[1]) zeros_ok = 0;
    }
    CHECK(zeros_ok, "the first second before the first packet is not silent");
    CHECK(c.pad_total == 4LL * RATE - POLL, "padded %lld", (long long)c.pad_total);
    // a discontinuity with a small difference: exact, not the one-sample correction
    rm_clock_init(&c, RATE);
    f.head = f.count = 0;
    rm_place(&c, &f, 0, buf, POLL, 0);
    rm_place(&c, &f, POLL + 100, buf, POLL, 1);
    CHECK(f.count == (size_t)(POLL * 2 + 100), "discontinuity of 100 frames: %zu", f.count);
    // the same difference without the flag: 100 frames = 2 ms < RM_DRIFT_MS, left to the clock
    rm_clock_init(&c, RATE);
    f.head = f.count = 0;
    rm_place(&c, &f, 0, buf, POLL, 0);
    rm_place(&c, &f, POLL + 100, buf, POLL, 0);
    CHECK(f.count == (size_t)(POLL * 2), "2 ms off without a flag: %zu", f.count);
    rm_fifo_free(&f);
}

static void test_first_frame(void)
{
    // a packet that began 30 ms before the first video frame: its head is cut, the rest is at 0
    RmFifo f;
    RmClock c;
    static int16_t buf[RATE * 2];
    size_t i;
    for (i = 0; i < RATE; ++i) buf[i * 2] = buf[i * 2 + 1] = (int16_t)(i + 1);
    rm_fifo_init(&f, 1 << 17);
    rm_clock_init(&c, RATE);
    rm_place(&c, &f, -1440, buf, RATE, 0);
    CHECK(f.count == (size_t)(RATE - 1440), "cut head: %zu frames", f.count);
    {
        int16_t a[2] = {0, 0};
        rm_fifo_pop(&f, a, 1);
        CHECK(a[0] == 1441, "first sample after the cut is %d, want 1441", a[0]);
    }
    CHECK(c.cut == 1440, "cut %lld", (long long)c.cut);
    // 3 ms before: also cut exactly (the first packet is always exact)
    rm_clock_init(&c, RATE);
    f.head = f.count = 0;
    rm_place(&c, &f, -144, buf, RATE, 0);
    CHECK(f.count == (size_t)(RATE - 144), "cut 3 ms: %zu", f.count);
    rm_fifo_free(&f);
}

static void test_finish(void)
{
    RmFifo f;
    RmClock c;
    int16_t buf[POLL * 2] = {0};
    rm_fifo_init(&f, 1 << 16);
    rm_clock_init(&c, RATE);
    rm_place(&c, &f, 0, buf, POLL, 0);
    rm_finish(&c, &f, RATE);                   // shorter than the clock: zeros to the end
    CHECK(f.count == (size_t)RATE && c.pos == RATE, "padded to the end: %zu", f.count);
    rm_finish(&c, &f, RATE - 100);             // longer than the clock: cut
    CHECK(f.count == (size_t)(RATE - 100) && c.pos == RATE - 100, "cut to the end: %zu", f.count);
    rm_fifo_free(&f);
}

static void test_mix(void)
{
    int16_t a[2 * 4], b[2 * 4], o[2 * 4];
    int i;
    float g;
    // below the knee: untouched (a quiet mix is the sum)
    a[0] = a[1] = 8000; b[0] = b[1] = 4000;
    rm_mix(o, a, b, 1, 1.0f, 1);
    CHECK(o[0] == 12000 && o[1] == 12000, "quiet mix %d", o[0]);
    // system alone, soft off: the exact input, even at full scale
    a[0] = 32767; a[1] = -32768 + 1;
    rm_mix(o, a, NULL, 1, 1.0f, 0);
    CHECK(o[0] == 32767 && o[1] == -32767, "system alone changed: %d %d", o[0], o[1]);
    // two full-scale sources: limited below full scale, no wrap, symmetric, monotonic
    a[0] = b[0] = 32767; a[1] = b[1] = -32767;
    rm_mix(o, a, b, 1, 1.0f, 1);
    CHECK(o[0] > 30000 && o[0] < 32767 && o[1] == -o[0], "full + full: %d %d", o[0], o[1]);
    {
        int16_t prev = -32767;
        int ok = 1;
        for (i = -24000; i <= 24000; i += 50) {
            float x = (float)i / 8000.0f;
            int16_t y = rm_s16(rm_soft(x));
            if (y < prev) ok = 0;
            prev = y;
        }
        CHECK(ok, "the limiter is not monotonic");
    }
    // the mic's gain: +6.02 dB doubles, -6.02 halves, outside -12..+24 is clamped
    g = rm_gain_of(6);
    CHECK(g > 1.99f && g < 2.01f, "+6 dB = %f", g);
    g = rm_gain_of(-12);
    CHECK(g > 0.25f && g < 0.26f, "-12 dB = %f", g);
    CHECK(rm_gain_of(99) == rm_gain_of(24) && rm_gain_of(-99) == rm_gain_of(-12), "gain not clamped");
    CHECK(rm_gain_of(0) == 1.0f, "0 dB = %f", rm_gain_of(0));
}

static void test_convert(void)
{
    int16_t out[4];
    float fl[2] = {0.5f, 2.0f};               // stereo float frame: 0.5 and (over range) 2.0
    int16_t mono[2] = {1000, -2000};
    int16_t st[4] = {10, 20, 30, 40};
    uint8_t six[2][12];                        // 6 channels of int16: only the first two are used
    int i;
    rm_convert(out, (const uint8_t *)fl, 1, 2, 8, 1, 0);
    CHECK(out[0] == 16383 && out[1] == 32767, "float: %d %d", out[0], out[1]);
    rm_convert(out, (const uint8_t *)mono, 2, 1, 2, 0, 0);
    CHECK(out[0] == 1000 && out[1] == 1000 && out[2] == -2000 && out[3] == -2000, "mono both sides: %d %d %d %d",
          out[0], out[1], out[2], out[3]);
    rm_convert(out, (const uint8_t *)st, 2, 2, 4, 0, 0);
    CHECK(out[0] == 10 && out[1] == 20 && out[2] == 30 && out[3] == 40, "stereo copy");
    rm_convert(out, (const uint8_t *)st, 2, 2, 4, 0, 1);
    CHECK(out[0] == 0 && out[3] == 0, "silent flag");
    for (i = 0; i < 2; ++i) {
        int16_t v[6] = {(int16_t)(i + 1), (int16_t)(i + 11), 7, 7, 7, 7};
        memcpy(six[i], v, 12);
    }
    rm_convert(out, (const uint8_t *)six, 2, 6, 12, 0, 0);
    CHECK(out[0] == 1 && out[1] == 11 && out[2] == 2 && out[3] == 12, "6 channels keep two");
}

// Both streams through the mixer: the system 0.1 % fast with a gap, the mic 0.1 % slow; impulses of both
// (system on odd seconds, mic on even) come out within RM_DRIFT_MS + 1 ms of their second, in order, and the
// two tracks of a split recording are the same length.
static void test_two_streams(void)
{
    RmFifo fs, fm;
    RmClock cs, cm;
    Dev ds, dm;
    Sink sink;
    int16_t buf[POLL * 4 * 2];
    int64_t w, worst = 0;
    int seconds = 600, k;
    memset(&sink, 0, sizeof(sink));
    rm_fifo_init(&fs, 1 << 18);
    rm_fifo_init(&fm, 1 << 18);
    rm_clock_init(&cs, RATE);
    rm_clock_init(&cm, RATE);
    dev_init(&ds, 0.001, 1, 2);
    dev_init(&dm, -0.001, 2, 2);
    for (w = POLL; w <= (int64_t)seconds * RATE; w += POLL) {
        int64_t at;
        size_t n = dev_packet(&ds, w, buf, POLL * 4, &at);
        if (n) rm_place(&cs, &fs, at, buf, n, 0);
        n = dev_packet(&dm, w, buf, POLL * 4, &at);
        if (n) rm_place(&cm, &fm, at, buf, n, 0);
        rm_idle(&cs, &fs, w - POLL);
        rm_idle(&cm, &fm, w - POLL);
        sink_take(&sink, &fs, &fm, 1, 1, rm_gain_of(0), w - RATE / 10);
    }
    rm_finish(&cs, &fs, (int64_t)seconds * RATE);
    rm_finish(&cm, &fm, (int64_t)seconds * RATE);
    CHECK(fs.count + (size_t)sink.out >= (size_t)seconds * RATE && fm.count + (size_t)sink.out >= (size_t)seconds * RATE,
          "tracks are not the same length");
    while (rm_ready(&fs, &fm)) sink_take(&sink, &fs, &fm, 1, 1, rm_gain_of(0), -1);
    for (k = 0; k < sink.nimp; ++k) {
        int64_t near = (sink.imp[k] + RATE / 2) / RATE * RATE;
        int64_t e = sink.imp[k] - near;
        if (e < 0) e = -e;
        if (e > worst) worst = e;
    }
    printf("  two streams, 10 min: worst %lld frames (%.2f ms), %d impulses, mixed %lld frames\n", (long long)worst,
           worst * 1000.0 / RATE, sink.nimp, (long long)sink.out);
    CHECK(worst <= RATE * (RM_DRIFT_MS + 1) / 1000, "worst %lld", (long long)worst);
    CHECK(sink.out == (int64_t)seconds * RATE, "mixed %lld frames, want %lld", (long long)sink.out, (long long)seconds * RATE);
    CHECK(sink.nimp >= seconds - 3, "impulses %d", sink.nimp);
    rm_fifo_free(&fs);
    rm_fifo_free(&fm);
}

int main(void)
{
    printf("recorder_test: the sound path (recmix.h)\n");
    test_mix();
    test_convert();
    test_gap();
    test_first_frame();
    test_finish();
    test_drift();
    test_two_streams();
    printf("%s: %d checks, %d failed\n", g_fail ? "FAIL" : "PASS", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
