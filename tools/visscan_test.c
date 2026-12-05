// visscan_test.c - checks visscan.h on drawn pictures with known answers.
//   visscan_test     (CI runs it on Linux; make visscan-test)
#include "visscan.h"

#include <stdio.h>
#include <stdlib.h>

typedef struct {
    int w, h;
    unsigned char *px;
} Pic;

static Pic pic_new(int w, int h, unsigned int rgb)
{
    Pic p;
    int i;

    p.w = w;
    p.h = h;
    p.px = (unsigned char *)malloc((size_t)w * h * 4);
    for (i = 0; i < w * h; ++i) {
        p.px[i * 4] = (unsigned char)(rgb & 0xFF);
        p.px[i * 4 + 1] = (unsigned char)((rgb >> 8) & 0xFF);
        p.px[i * 4 + 2] = (unsigned char)((rgb >> 16) & 0xFF);
        p.px[i * 4 + 3] = 0;
    }
    return p;
}

static void fill(Pic *p, int l, int t, int r, int b, unsigned int rgb)
{
    int x, y;

    for (y = t; y < b; ++y)
        for (x = l; x < r; ++x) {
            unsigned char *q = p->px + ((size_t)y * p->w + x) * 4;
            q[0] = (unsigned char)(rgb & 0xFF);
            q[1] = (unsigned char)((rgb >> 8) & 0xFF);
            q[2] = (unsigned char)((rgb >> 16) & 0xFF);
        }
}

// A line of text: glyph strokes w x h, gap apart, from x to x_end.
static void text_line(Pic *p, int x, int x_end, int y, int stroke_w, int stroke_h, int gap)
{
    for (; x + stroke_w <= x_end; x += stroke_w + gap)
        fill(p, x, y, x + stroke_w, y + stroke_h, 0x202020);
}

static int g_failed, g_checks;

static VsBox g_boxes[512];

static int run(const Pic *p, double scale, unsigned int skip)
{
    return vs_find(p->px, p->w, p->h, p->w * 4, scale, skip, g_boxes, 512);
}

static void expect_count(const char *what, int got, int want)
{
    ++g_checks;
    if (got != want) {
        int i;
        printf("FAIL %s: %d boxes, want %d\n", what, got, want);
        for (i = 0; i < got && i < 12; ++i)
            printf("  box %d,%d-%d,%d\n", g_boxes[i].left, g_boxes[i].top, g_boxes[i].right, g_boxes[i].bottom);
        ++g_failed;
    }
}

// A box within tol px of l,t,r,b among the n found.
static void expect_box(const char *what, int n, int l, int t, int r, int b, int tol)
{
    int i;

    ++g_checks;
    for (i = 0; i < n; ++i)
        if (abs(g_boxes[i].left - l) <= tol && abs(g_boxes[i].top - t) <= tol &&
            abs(g_boxes[i].right - r) <= tol && abs(g_boxes[i].bottom - b) <= tol)
            return;
    printf("FAIL %s: no box near %d,%d-%d,%d among %d\n", what, l, t, r, b, n);
    for (i = 0; i < n && i < 12; ++i)
        printf("  box %d,%d-%d,%d\n", g_boxes[i].left, g_boxes[i].top, g_boxes[i].right, g_boxes[i].bottom);
    ++g_failed;
}

int main(void)
{
    Pic p;
    int n;

    p = pic_new(400, 300, 0xFFFFFF);
    expect_count("blank", run(&p, 1.0, VS_NO_SKIP), 0);
    free(p.px);

    p = pic_new(400, 300, 0xF4F4F4);
    fill(&p, 50, 50, 70, 70, 0x303030);
    n = run(&p, 1.0, VS_NO_SKIP);
    expect_count("one icon", n, 1);
    expect_box("one icon", n, 50, 50, 70, 70, 1);
    free(p.px);

    // Letters 3 px apart make one line; a second line 14 px lower is its own.
    p = pic_new(400, 300, 0xFFFFFF);
    text_line(&p, 100, 220, 150, 4, 9, 3);
    text_line(&p, 100, 180, 173, 4, 9, 3);
    n = run(&p, 1.0, VS_NO_SKIP);
    expect_count("two lines of text", n, 2);
    expect_box("first line", n, 100, 150, 216, 159, 2);
    expect_box("second line", n, 100, 173, 174, 182, 2);
    free(p.px);

    // Toolbar icons 16 px apart stay apart.
    p = pic_new(400, 300, 0xFFFFFF);
    fill(&p, 270, 47, 290, 66, 0x404040);
    fill(&p, 306, 47, 332, 66, 0x404040);
    fill(&p, 348, 47, 370, 66, 0x404040);
    expect_count("three toolbar icons", run(&p, 1.0, VS_NO_SKIP), 3);
    free(p.px);

    // A separator right under an icon and a rule beside it do not join them.
    p = pic_new(400, 300, 0xFFFFFF);
    fill(&p, 0, 200, 400, 201, 0xC0C0C0);
    fill(&p, 30, 203, 52, 225, 0x202020);
    fill(&p, 80, 203, 102, 225, 0x202020);
    fill(&p, 60, 100, 61, 290, 0xC0C0C0);
    n = run(&p, 1.0, VS_NO_SKIP);
    expect_count("icons along rules", n, 2);
    expect_box("icon by the rule", n, 30, 203, 52, 225, 1);
    free(p.px);

    // The window's own 1 px frame, and a selected row's frame, are no boxes;
    // the text inside the row is.
    p = pic_new(400, 300, 0xFFFFFF);
    fill(&p, 0, 0, 400, 1, 0x606060);
    fill(&p, 0, 299, 400, 300, 0x606060);
    fill(&p, 0, 0, 1, 300, 0x606060);
    fill(&p, 399, 0, 400, 300, 0x606060);
    fill(&p, 20, 100, 380, 160, 0xE6E6E6);
    text_line(&p, 40, 160, 120, 4, 9, 3);
    n = run(&p, 1.0, VS_NO_SKIP);
    expect_count("frames", n, 1);
    expect_box("text in a selected row", n, 40, 120, 156, 129, 2);
    free(p.px);

    // A panel over a quarter of the picture is no element.
    p = pic_new(400, 300, 0xFFFFFF);
    fill(&p, 20, 20, 300, 250, 0x000000);
    fill(&p, 21, 21, 299, 249, 0xFFFFFF);
    {
        int x;
        for (x = 30; x < 290; x += 6)
            fill(&p, x, 30, x + 3, 240, 0x404040);
    }
    expect_count("panel", run(&p, 1.0, VS_NO_SKIP), 0);
    free(p.px);

    // What the capture did not paint (magenta here) makes no edge.
    p = pic_new(400, 300, 0xFFFFFF);
    fill(&p, 200, 0, 400, 300, 0xFF00FF);
    fill(&p, 50, 50, 70, 70, 0x303030);
    n = run(&p, 1.0, 0xFF00FF);
    expect_count("unpainted half", n, 1);
    free(p.px);

    // At 200%: strokes 6 px apart still join (the join scales), icons 24 px
    // apart do not.
    p = pic_new(800, 600, 0xFFFFFF);
    text_line(&p, 100, 400, 100, 8, 18, 6);
    fill(&p, 100, 300, 140, 340, 0x303030);
    fill(&p, 164, 300, 204, 340, 0x303030);
    n = run(&p, 2.0, VS_NO_SKIP);
    expect_count("200 percent", n, 3);
    free(p.px);

    // A picture over VS_MAX_PIXELS is read at half size; boxes come back in
    // full-size pixels.
    p = pic_new(2400, 1800, 0xFFFFFF);
    fill(&p, 1000, 800, 1040, 840, 0x303030);
    n = run(&p, 1.0, VS_NO_SKIP);
    expect_count("large picture", n, 1);
    expect_box("large picture", n, 1000, 800, 1040, 840, 3);
    free(p.px);

    printf("visscan_test: %d of %d checks passed\n", g_checks - g_failed, g_checks);
    return g_failed ? 1 : 0;
}
