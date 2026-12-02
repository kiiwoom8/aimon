/*
 * rig_render - render Aimon rig clips to raw frames for checks and comparison videos.
 *
 *   rig_render <file.airg> <out.raw> --fps 60 --seq idle:4,walk:3 [--blend 0.25] [--scale 2]
 *              [--look-orbit] [--mirror]
 *   rig_render --info <file.airg>
 *   rig_render <file.airg> --seq ... --bench N [--scale k] [--look-orbit]   (no output file)
 *
 * Plays the sequence (clip:seconds entries, crossfaded by --blend), steps at 1/fps and writes
 * out.raw = every frame as straight-alpha RGBA (w*h*4 each), plus out.raw.txt = "w h frames fps".
 * --look-orbit moves the look target around a circle (6 s period); otherwise it stays at 0,0.
 *
 * Build: gcc -std=gnu11 -O2 -I. tools/rig_render.c aimon_rig.c -lm -o rig_render
 */
#include "../aimon_rig.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <time.h>
#endif

#define MAX_SEQ 64

/* Monotonic milliseconds for --bench. */
static double now_ms(void)
{
#ifdef _WIN32
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return 1000.0 * (double)c.QuadPart / (double)f.QuadPart;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return 1000.0 * (double)ts.tv_sec + (double)ts.tv_nsec / 1e6;
#endif
}

static uint8_t *read_file(const char *path, size_t *len)
{
    FILE *f = fopen(path, "rb");
    uint8_t *buf;
    long n;
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) || (n = ftell(f)) < 0 || fseek(f, 0, SEEK_SET)) { fclose(f); return NULL; }
    buf = (uint8_t *)malloc(n ? (size_t)n : 1);
    if (!buf || fread(buf, 1, (size_t)n, f) != (size_t)n) { free(buf); fclose(f); return NULL; }
    fclose(f);
    *len = (size_t)n;
    return buf;
}

static int cmp_double(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : x > y;
}

static void print_info(const AimonRig *rig)
{
    int cw, ch, i;
    float px, py;
    aimon_rig_canvas(rig, &cw, &ch, &px, &py);
    printf("canvas %dx%d pivot %.1f,%.1f\n", cw, ch, px, py);
    printf("bones (%d):", aimon_rig_bone_count(rig));
    for (i = 0; i < aimon_rig_bone_count(rig); i++) printf(" %s", aimon_rig_bone_name(rig, i));
    printf("\nslots (%d):", aimon_rig_slot_count(rig));
    for (i = 0; i < aimon_rig_slot_count(rig); i++) printf(" %s", aimon_rig_slot_name(rig, i));
    printf("\nattachments (%d):", aimon_rig_attachment_count(rig));
    for (i = 0; i < aimon_rig_attachment_count(rig); i++) printf(" %s", aimon_rig_attachment_name(rig, i));
    printf("\nclips (%d):\n", aimon_rig_clip_count(rig));
    for (i = 0; i < aimon_rig_clip_count(rig); i++)
        printf("  %-24s %.3f s %s\n", aimon_rig_clip_name(rig, i), aimon_rig_clip_duration(rig, i),
               aimon_rig_clip_loops(rig, i) ? "loop" : "once");
}

int main(int argc, char **argv)
{
    const char *in_path = NULL, *out_path = NULL, *seq = NULL;
    float fps = 60.0f, blend = 0.25f, scale = 1.0f;
    int orbit = 0, mirror = 0, info = 0, bench = 0, i;
    double t_step = 0.0, t_render = 0.0, *rt = NULL;
    size_t len = 0;
    uint8_t *data, *bgra, *rgba;
    AimonRig *rig;
    AimonRigState st;
    int clips[MAX_SEQ], nseq = 0, w, h, cw, ch, frames = 0;
    float secs[MAX_SEQ];
    char *seqbuf, *tok;
    FILE *out;
    char txt[1024];

    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--info")) info = 1;
        else if (!strcmp(argv[i], "--look-orbit")) orbit = 1;
        else if (!strcmp(argv[i], "--mirror")) mirror = 1;
        else if (!strcmp(argv[i], "--bench") && i + 1 < argc) bench = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--fps") && i + 1 < argc) fps = (float)atof(argv[++i]);
        else if (!strcmp(argv[i], "--seq") && i + 1 < argc) seq = argv[++i];
        else if (!strcmp(argv[i], "--blend") && i + 1 < argc) blend = (float)atof(argv[++i]);
        else if (!strcmp(argv[i], "--scale") && i + 1 < argc) scale = (float)atof(argv[++i]);
        else if (argv[i][0] != '-' && !in_path) in_path = argv[i];
        else if (argv[i][0] != '-' && !out_path) out_path = argv[i];
        else { fprintf(stderr, "unknown or incomplete option: %s\n", argv[i]); return 2; }
    }
    if (!in_path || (!info && ((!out_path && !bench) || !seq))) {
        fprintf(stderr, "usage: rig_render <file.airg> <out.raw> --fps N --seq clip:sec,... [--blend s] "
                        "[--scale k] [--look-orbit] [--mirror]\n       rig_render --info <file.airg>\n");
        return 2;
    }
    if (!(fps > 0.0f) || !(scale > 0.0f) || blend < 0.0f) { fprintf(stderr, "bad --fps/--scale/--blend\n"); return 2; }

    data = read_file(in_path, &len);
    if (!data) { fprintf(stderr, "cannot read %s\n", in_path); return 1; }
    rig = aimon_rig_load(data, len);
    free(data);
    if (!rig) { fprintf(stderr, "%s: not a valid AIRG v1 file\n", in_path); return 1; }
    if (info) { print_info(rig); aimon_rig_free(rig); return 0; }

    seqbuf = (char *)malloc(strlen(seq) + 1);
    strcpy(seqbuf, seq);
    for (tok = strtok(seqbuf, ","); tok; tok = strtok(NULL, ",")) {
        char *colon = strchr(tok, ':');
        if (nseq >= MAX_SEQ || !colon) { fprintf(stderr, "bad --seq entry '%s' (want clip:seconds)\n", tok); return 2; }
        *colon = 0;
        clips[nseq] = aimon_rig_clip_index(rig, tok);
        secs[nseq] = (float)atof(colon + 1);
        if (clips[nseq] < 0) { fprintf(stderr, "no clip '%s' in %s\n", tok, in_path); return 1; }
        if (!(secs[nseq] > 0.0f)) { fprintf(stderr, "bad seconds in '%s'\n", colon + 1); return 2; }
        nseq++;
    }
    if (!nseq) { fprintf(stderr, "empty --seq\n"); return 2; }

    aimon_rig_canvas(rig, &cw, &ch, NULL, NULL);
    w = (int)ceilf((float)cw * scale);
    h = (int)ceilf((float)ch * scale);
    bgra = (uint8_t *)malloc((size_t)w * h * 4);
    rgba = (uint8_t *)malloc((size_t)w * h * 4);
    out = bench ? NULL : fopen(out_path, "wb");
    if (!bgra || !rgba || (!out && !bench)) { fprintf(stderr, "cannot open output / allocate\n"); return 1; }

    aimon_rig_state_init(&st, rig, 1234u);
    if (bench) rt = (double *)malloc((size_t)bench * sizeof(double));
    if (bench && !rt) return 1;
    {
        float dt = 1.0f / fps, t = 0.0f;
        int e;
        do for (e = 0; e < nseq && !(bench && frames >= bench); e++) {
            int n = (int)floorf(secs[e] * fps + 0.5f), f;
            aimon_rig_play(&st, rig, clips[e], e == 0 ? 0.0f : blend);
            for (f = 0; f < n; f++, t += dt, frames++) {
                AimonRigInput in;
                size_t p;
                in.breath = AIMON_RIG_BREATH_DEFAULT;
                in.look_x = orbit ? cosf(2.0f * 3.14159265f * t / 6.0f) : 0.0f;
                in.look_y = orbit ? sinf(2.0f * 3.14159265f * t / 6.0f) : 0.0f;
                if (bench) {
                    double a = now_ms(), b;
                    aimon_rig_step(rig, &st, dt, &in);
                    b = now_ms();
                    aimon_rig_render(rig, &st, bgra, w, h, scale, mirror);
                    t_step += b - a;
                    t_render += now_ms() - b;
                    rt[frames] = now_ms() - b;
                    if (frames + 1 >= bench) { frames++; break; }
                    continue;
                }
                aimon_rig_step(rig, &st, dt, &in);
                aimon_rig_render(rig, &st, bgra, w, h, scale, mirror);
                for (p = 0; p < (size_t)w * h; p++) {      /* premultiplied BGRA -> straight RGBA */
                    const uint8_t *s = bgra + p * 4;
                    uint8_t *d = rgba + p * 4;
                    unsigned a = s[3];
                    if (a == 0) { d[0] = d[1] = d[2] = d[3] = 0; continue; }
                    d[0] = (uint8_t)(s[2] * 255u / a > 255u ? 255u : s[2] * 255u / a);
                    d[1] = (uint8_t)(s[1] * 255u / a > 255u ? 255u : s[1] * 255u / a);
                    d[2] = (uint8_t)(s[0] * 255u / a > 255u ? 255u : s[0] * 255u / a);
                    d[3] = (uint8_t)a;
                }
                if (fwrite(rgba, 4, (size_t)w * h, out) != (size_t)w * h) { fprintf(stderr, "write failed\n"); return 1; }
            }
        } while (bench && frames < bench);
    }
    if (bench) {
        qsort(rt, (size_t)frames, sizeof(double), cmp_double);
        printf("%d frames %dx%d: step %.4f ms/frame, render %.4f ms/frame (median %.4f, best %.4f)\n",
               frames, w, h, t_step / frames, t_render / frames, rt[frames / 2], rt[0]);
        return 0;
    }
    fclose(out);
    snprintf(txt, sizeof txt, "%s.txt", out_path);
    out = fopen(txt, "wb");
    if (!out) { fprintf(stderr, "cannot write %s\n", txt); return 1; }
    fprintf(out, "%d %d %d %g\n", w, h, frames, (double)fps);
    fclose(out);
    printf("%d frames %dx%d @ %g fps -> %s\n", frames, w, h, (double)fps, out_path);
    free(bgra); free(rgba); free(seqbuf);
    aimon_rig_free(rig);
    return 0;
}
