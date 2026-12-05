// visscan.h - what in a window's picture looks like something to click: icons,
// pictures and lines of text, as boxes. uia.c uses it for windows that tell UI
// Automation next to nothing (an app that draws its own controls); see
// HISTORY, "KakaoTalk gets labels from its picture".
// Pure (no Windows call), so tools/visscan_test.c checks it in CI.
//
// 1. Edges: a pixel differs from its right or lower neighbour by more than
//    VS_EDGE_MIN in a colour channel. Flat backgrounds and soft gradients
//    have none; text, icons and pictures are dense with them.
// 2. Rules out: a straight run of edge pixels VS_RULE_PX long, across or
//    down, is a frame, a separator or a selection border, and it would join
//    everything along it into one box. The picture's outer margin goes too
//    (the window's own border).
// 3. Joined: edges up to VS_JOIN_X apart side by side and VS_JOIN_Y apart
//    above and below belong together, so letters make a word and words a
//    line, and an icon's strokes one icon, while lines of text stay apart.
// 4. Boxes: each joined group's bounds over its own edge pixels; a speck
//    under VS_MIN_PX either way, and a panel over a quarter of the picture,
//    are left out.
// Lengths are at 96 dpi and scale with the window's dpi. A picture over
// VS_MAX_PIXELS is read at half size (or less) and the boxes scaled back.
#ifndef VISSCAN_H
#define VISSCAN_H

#include <stdlib.h>
#include <string.h>

#define VS_EDGE_MIN   24
#define VS_RULE_PX    48
#define VS_JOIN_X     5
#define VS_JOIN_Y     2
#define VS_MIN_PX     4
#define VS_MARGIN_PX  2
#define VS_MAX_PIXELS 4000000L
#define VS_NO_SKIP    0xFFFFFFFFu

typedef struct { int left, top, right, bottom; } VsBox;

static int vs_px(double v)
{
    int n = (int)(v + 0.5);
    return n < 1 ? 1 : n;
}

// px: 32-bit pixels (blue, green, red, unused), rows top-down, stride bytes
// apart. scale: the window's dpi / 96. skip: a 0xRRGGBB colour that is no
// picture (what the capture did not paint), or VS_NO_SKIP. Writes up to max
// boxes in reading order and returns how many; -1 when out of memory.
static int vs_find(const unsigned char *px, int w, int h, int stride,
                   double scale, unsigned int skip, VsBox *out, int max)
{
    int step = 1, sw, sh, x, y, i, n = 0, gx, gy, margin, rule, minpx;
    unsigned char *rgb = NULL, *keep = NULL, *edge = NULL, *tmp = NULL, *closed = NULL;
    int *stack = NULL, cap = 0;
    long long limit;

    if (!px || w <= 0 || h <= 0 || !out || max <= 0)
        return 0;
    while ((long long)(w / step) * (h / step) > VS_MAX_PIXELS)
        ++step;
    sw = w / step;
    sh = h / step;
    if (sw < 3 || sh < 3)
        return 0;
    scale /= step;
    rgb = (unsigned char *)malloc((size_t)sw * sh * 3);
    keep = (unsigned char *)malloc((size_t)sw * sh);
    edge = (unsigned char *)calloc((size_t)sw * sh, 1);
    tmp = (unsigned char *)malloc((size_t)sw * sh);
    closed = (unsigned char *)malloc((size_t)sw * sh);
    if (!rgb || !keep || !edge || !tmp || !closed) {
        n = -1;
        goto done;
    }

    // The picture at 1/step size (the mean of each step x step block); a
    // block with an unpainted pixel is unpainted.
    for (y = 0; y < sh; ++y) {
        for (x = 0; x < sw; ++x) {
            unsigned sum[3] = { 0, 0, 0 };
            int painted = 1, dy, dx;
            for (dy = 0; dy < step; ++dy) {
                const unsigned char *p = px + (size_t)(y * step + dy) * stride + (size_t)x * step * 4;
                for (dx = 0; dx < step; ++dx, p += 4) {
                    unsigned c = ((unsigned)p[2] << 16) | ((unsigned)p[1] << 8) | p[0];
                    if (skip != VS_NO_SKIP && c == (skip & 0xFFFFFFu))
                        painted = 0;
                    sum[0] += p[0];
                    sum[1] += p[1];
                    sum[2] += p[2];
                }
            }
            i = y * sw + x;
            keep[i] = (unsigned char)painted;
            rgb[i * 3] = (unsigned char)(sum[0] / (unsigned)(step * step));
            rgb[i * 3 + 1] = (unsigned char)(sum[1] / (unsigned)(step * step));
            rgb[i * 3 + 2] = (unsigned char)(sum[2] / (unsigned)(step * step));
        }
    }

    // 1. Edges, against the right and the lower neighbour.
    for (y = 0; y < sh; ++y) {
        for (x = 0; x < sw; ++x) {
            int c, d = 0, j;
            i = y * sw + x;
            if (!keep[i])
                continue;
            if (x + 1 < sw && keep[i + 1])
                for (c = 0; c < 3; ++c) {
                    j = abs((int)rgb[i * 3 + c] - (int)rgb[(i + 1) * 3 + c]);
                    if (j > d) d = j;
                }
            if (y + 1 < sh && keep[i + sw])
                for (c = 0; c < 3; ++c) {
                    j = abs((int)rgb[i * 3 + c] - (int)rgb[(i + sw) * 3 + c]);
                    if (j > d) d = j;
                }
            if (d > VS_EDGE_MIN)
                edge[i] = 1;
        }
    }

    // 2. The margin, then rules across, then rules down.
    margin = vs_px(VS_MARGIN_PX * scale);
    for (y = 0; y < sh; ++y)
        for (x = 0; x < sw; ++x)
            if (y < margin || y >= sh - margin || x < margin || x >= sw - margin)
                edge[y * sw + x] = 0;
    rule = vs_px(VS_RULE_PX * scale);
    for (y = 0; y < sh; ++y) {
        for (x = 0; x < sw;) {
            int x1 = x;
            while (x1 < sw && edge[y * sw + x1])
                ++x1;
            if (x1 - x >= rule)
                memset(edge + y * sw + x, 0, (size_t)(x1 - x));
            x = x1 > x ? x1 : x + 1;
        }
    }
    for (x = 0; x < sw; ++x) {
        for (y = 0; y < sh;) {
            int y1 = y;
            while (y1 < sh && edge[y1 * sw + x])
                ++y1;
            if (y1 - y >= rule)
                for (i = y; i < y1; ++i)
                    edge[i * sw + x] = 0;
            y = y1 > y ? y1 : y + 1;
        }
    }

    // 3. Joined: across by gx, then down by gy (running counts).
    gx = vs_px(VS_JOIN_X * scale);
    gy = vs_px(VS_JOIN_Y * scale);
    for (y = 0; y < sh; ++y) {
        const unsigned char *e = edge + y * sw;
        int count = 0;
        for (x = 0; x < gx && x < sw; ++x)
            count += e[x];
        for (x = 0; x < sw; ++x) {
            if (x + gx < sw) count += e[x + gx];
            if (x - gx - 1 >= 0) count -= e[x - gx - 1];
            tmp[y * sw + x] = count > 0;
        }
    }
    for (x = 0; x < sw; ++x) {
        int count = 0;
        for (y = 0; y < gy && y < sh; ++y)
            count += tmp[y * sw + x];
        for (y = 0; y < sh; ++y) {
            if (y + gy < sh) count += tmp[(y + gy) * sw + x];
            if (y - gy - 1 >= 0) count -= tmp[(y - gy - 1) * sw + x];
            closed[y * sw + x] = count > 0;
        }
    }

    // 4. Each joined group (8 neighbours), cleared as it is walked.
    minpx = vs_px(VS_MIN_PX * scale);
    limit = (long long)sw * sh / 4;
    for (i = 0; i < sw * sh && n < max; ++i) {
        int top = 0, l = sw, t = sh, r = -1, b = -1;
        if (!closed[i])
            continue;
        closed[i] = 0;
        if (top == cap) {
            int *grown = (int *)realloc(stack, (size_t)(cap ? cap * 2 : 4096) * sizeof(int));
            if (!grown) { n = -1; goto done; }
            stack = grown;
            cap = cap ? cap * 2 : 4096;
        }
        stack[top++] = i;
        while (top > 0) {
            int p = stack[--top], px0 = p % sw, py0 = p / sw, dx, dy;
            if (edge[p]) {
                if (px0 < l) l = px0;
                if (px0 > r) r = px0;
                if (py0 < t) t = py0;
                if (py0 > b) b = py0;
            }
            for (dy = -1; dy <= 1; ++dy) {
                for (dx = -1; dx <= 1; ++dx) {
                    int qx = px0 + dx, qy = py0 + dy, q;
                    if (qx < 0 || qy < 0 || qx >= sw || qy >= sh)
                        continue;
                    q = qy * sw + qx;
                    if (!closed[q])
                        continue;
                    closed[q] = 0;
                    if (top == cap) {
                        int *grown = (int *)realloc(stack, (size_t)cap * 2 * sizeof(int));
                        if (!grown) { n = -1; goto done; }
                        stack = grown;
                        cap *= 2;
                    }
                    stack[top++] = q;
                }
            }
        }
        if (r < 0 || r - l + 1 < minpx || b - t + 1 < minpx ||
            (long long)(r - l + 1) * (b - t + 1) > limit)
            continue;
        out[n].left = l * step;
        out[n].top = t * step;
        out[n].right = (r + 1) * step;
        out[n].bottom = (b + 1) * step;
        ++n;
    }

done:
    free(rgb);
    free(keep);
    free(edge);
    free(tmp);
    free(closed);
    free(stack);
    return n;
}

#endif
