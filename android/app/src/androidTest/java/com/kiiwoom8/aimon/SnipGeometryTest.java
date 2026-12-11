package com.kiiwoom8.aimon;

import org.junit.Test;

import static org.junit.Assert.*;

/* 캡처's arithmetic (SnipGeometry): the rectangle and its corner handles, the freeform cut, the black picture of a protected
   screen. Plain JUnit, no device needed. */
public class SnipGeometryTest {
    @Test public void rectIsOrderedAndInsideThePicture() {
        assertArrayEquals(new int[]{10, 20, 110, 220}, SnipGeometry.rect(110, 220, 10, 20, 1080, 2400));
        assertArrayEquals(new int[]{0, 0, 1080, 2400}, SnipGeometry.rect(-50, -9, 5000, 9000, 1080, 2400));
        assertFalse(SnipGeometry.usable(SnipGeometry.rect(5, 5, 20, 400, 1080, 2400)));   // thinner than MIN_SIDE
        assertTrue(SnipGeometry.usable(SnipGeometry.rect(5, 5, 300, 400, 1080, 2400)));
    }

    @Test public void handlesAreFoundAndDragged() {
        int[] r = {100, 200, 500, 700};
        assertEquals(SnipGeometry.TL, SnipGeometry.handleAt(r, 110, 190, 40));
        assertEquals(SnipGeometry.BR, SnipGeometry.handleAt(r, 520, 710, 40));
        assertEquals(SnipGeometry.INSIDE, SnipGeometry.handleAt(r, 300, 450, 40));
        assertEquals(SnipGeometry.NONE, SnipGeometry.handleAt(r, 800, 450, 40));
        // the opposite corner stays; a drag past it stops MIN_SIDE short
        assertArrayEquals(new int[]{150, 250, 500, 700}, SnipGeometry.drag(r, SnipGeometry.TL, 150, 250, 0, 0, 1080, 2400));
        assertArrayEquals(new int[]{500 - SnipGeometry.MIN_SIDE, 200, 500, 700}, SnipGeometry.drag(r, SnipGeometry.TL, 900, 200, 0, 0, 1080, 2400));
        assertArrayEquals(new int[]{100, 200, 1080, 2400}, SnipGeometry.drag(r, SnipGeometry.BR, 5000, 5000, 0, 0, 1080, 2400));
        // moving keeps it inside the picture and its size
        assertArrayEquals(new int[]{680, 200, 1080, 700}, SnipGeometry.drag(r, SnipGeometry.INSIDE, 0, 0, 5000, 0, 1080, 2400));
        assertArrayEquals(new int[]{0, 0, 400, 500}, SnipGeometry.drag(r, SnipGeometry.INSIDE, 0, 0, -5000, -5000, 1080, 2400));
    }

    @Test public void lassoBoundsNeedThreePointsAndSize() {
        float[] xs = {0, 8, 0}, ys = {0, 0, 8};
        assertNull("too few points", SnipGeometry.bounds(xs, ys, 2, 100, 100));
        assertNull("thinner than MIN_SIDE", SnipGeometry.bounds(xs, ys, 3, 100, 100));
        float[] bx = {10, 90, 10}, by = {10, 10, 70};
        assertArrayEquals(new int[]{10, 10, 90, 70}, SnipGeometry.bounds(bx, by, 3, 100, 100));
        float[] ox = {-30, 400, -30}, oy = {-5, -5, 500};
        assertArrayEquals(new int[]{0, 0, 100, 100}, SnipGeometry.bounds(ox, oy, 3, 100, 100));   // inside the picture
    }

    @Test public void lassoMaskMatchesThePolygonTest() {
        int w = 60, h = 60;
        int[] src = new int[w * h];
        for (int i = 0; i < src.length; i++) src[i] = 0xFF112233;
        float[] xs = {5, 55, 30, 55, 5}, ys = {5, 10, 30, 55, 50};   // a concave arrow
        int[] box = SnipGeometry.bounds(xs, ys, 5, w, h);
        assertArrayEquals(new int[]{5, 5, 55, 55}, box);
        int[] out = SnipGeometry.lassoPixels(src, w, h, xs, ys, 5, box);
        int bw = box[2] - box[0], kept = 0;
        for (int y = 0; y < box[3] - box[1]; y++) {
            for (int x = 0; x < bw; x++) {
                boolean in = SnipGeometry.inside(xs, ys, 5, box[0] + x + 0.5f, box[1] + y + 0.5f);
                assertEquals("pixel " + x + "," + y, in ? 0xFF112233 : 0, out[y * bw + x]);
                if (in) kept++;
            }
        }
        assertTrue("some inside, some out", kept > 200 && kept < bw * (box[3] - box[1]) - 200);
        assertEquals(0, out[(30 - 5) * bw + (50 - 5)]);            // (50,30) is in the arrow's notch: transparent
        assertEquals(0xFF112233, out[(30 - 5) * bw + (10 - 5)]);   // (10,30) is in its body
    }

    @Test public void aBlackPictureIsBlank() {
        int w = 200, h = 300;
        int[] px = new int[w * h];
        java.util.Arrays.fill(px, 0xFF000000);
        assertTrue(SnipGeometry.blank(px, w, h));
        java.util.Arrays.fill(px, 0xFF101010);
        assertFalse(SnipGeometry.blank(px, w, h));
        java.util.Arrays.fill(px, 0xFF000000);
        for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) if (x % 7 == 0 && y % 7 == 0) px[y * w + x] = 0xFFFFFFFF;
        assertFalse("a picture with content is not blank", SnipGeometry.blank(px, w, h));
    }

    @Test public void modesMapBothWays() {
        assertEquals(SnipGeometry.RECT, SnipGeometry.toolOf("rect"));
        assertEquals(SnipGeometry.RECT, SnipGeometry.toolOf(null));
        assertEquals(SnipGeometry.FREE, SnipGeometry.toolOf("free"));
        assertEquals("a phone has no windows: window opens as the whole screen", SnipGeometry.SCREEN, SnipGeometry.toolOf("window"));
        assertEquals("screen", SnipGeometry.modeOf(SnipGeometry.toolOf("screen")));
        assertEquals("free", SnipGeometry.modeOf(SnipGeometry.FREE));
    }
}
