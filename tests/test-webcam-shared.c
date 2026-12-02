/* SPDX-License-Identifier: GPL-2.0-only OR BSD-3-Clause */
/*
 * Offline tests for webcam-shared.h: mode lookup, frame transform
 * (640-wide scaling, black tail for VBI-pending heights) and the
 * BT.601 limited-range UYVY -> RGB24 conversion.
 */
#include <stdio.h>
#include <stdlib.h>

#include "webcam-shared.h"

static int failures;

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        failures++; \
    } \
} while (0)

/* keep the unused sink helpers from warning */
static void (*const unused_fns[])(void) = {
    (void (*)(void))sink_route, (void (*)(void))sink_open,
    (void (*)(void))sink_close, (void (*)(void))frame_cb,
};

static uint8_t src[720 * 576 * 2];
static uint8_t dst[720 * 608 * 2];

static void rgb_of(uint8_t y, uint8_t u, uint8_t v, uint8_t out[3])
{
    static const struct mode_def one_pair = { "t", 2, 1, 1, 0, 0 };
    const struct mode_def *saved = g_mode;
    uint8_t in[4] = { u, y, v, y }, rgb[6];

    g_mode = &one_pair;
    uyvy_to_rgb24(in, sizeof(in), rgb);
    g_mode = saved;
    out[0] = rgb[0]; out[1] = rgb[1]; out[2] = rgb[2];
}

static int near(int a, int b)
{
    return abs(a - b) <= 2;
}

static void test_rgb(void)
{
    uint8_t c[3];

    fprintf(stderr, "test_rgb\n");
    rgb_of(16, 128, 128, c);          /* black */
    CHECK(c[0] == 0 && c[1] == 0 && c[2] == 0);
    rgb_of(235, 128, 128, c);         /* white */
    CHECK(c[0] == 255 && c[1] == 255 && c[2] == 255);
    rgb_of(126, 128, 128, c);         /* mid grey */
    CHECK(near(c[0], 128) && c[0] == c[1] && c[1] == c[2]);
    rgb_of(81, 90, 240, c);           /* BT.601 100% red */
    CHECK(near(c[0], 255) && near(c[1], 0) && near(c[2], 0));
    rgb_of(145, 54, 34, c);           /* BT.601 100% green */
    CHECK(near(c[0], 0) && near(c[1], 255) && near(c[2], 0));
    rgb_of(41, 240, 110, c);          /* BT.601 100% blue */
    CHECK(near(c[0], 0) && near(c[1], 0) && near(c[2], 255));
    rgb_of(0, 0, 0, c);               /* out of range clamps, no wrap */
    CHECK(c[0] == 0 && c[1] <= 255 && c[2] == 0);
}

static void test_modes(void)
{
    fprintf(stderr, "test_modes\n");
    CHECK(find_mode("720x576") == &g_modes[3]);
    CHECK(find_mode("640x480")->ntsc == 1);
    CHECK(find_mode("720x608")->vbi == 1);
    CHECK(find_mode("1x1") == NULL);
    CHECK(native_height(find_mode("720x486")) == 480);
    CHECK(native_height(find_mode("720x608")) == 576);
}

static void test_transform_640(void)
{
    size_t n, i;
    int po;

    fprintf(stderr, "test_transform_640\n");
    /* tag each 4-byte UYVY pair with its pair index */
    for (i = 0; i < 720 * 480 * 2; i += 4) {
        size_t pair = (i % 1440) / 4;
        src[i] = src[i + 1] = src[i + 2] = src[i + 3] = (uint8_t)pair;
    }
    g_mode = find_mode("640x480");
    n = transform_frame(src, 720 * 480 * 2, dst);
    CHECK(n == 640 * 480 * 2);
    for (po = 0; po < 320; po++) {
        int want = po * 9 / 8;        /* 360 in -> 320 out */
        if (dst[po * 4] != (uint8_t)want || dst[po * 4 + 3] != (uint8_t)want) {
            CHECK(!"pair mapping");
            break;
        }
    }
    CHECK(dst[319 * 4] < 360);
}

static void test_transform_vbi_tail(void)
{
    size_t n;

    fprintf(stderr, "test_transform_vbi_tail\n");
    memset(src, 0x55, 720 * 576 * 2);
    g_mode = find_mode("720x608");
    n = transform_frame(src, 720 * 576 * 2, dst);
    CHECK(n == 720 * 608 * 2);
    CHECK(dst[575 * 1440] == 0x55);           /* last real line */
    CHECK(dst[576 * 1440] == 0x80);           /* tail: U */
    CHECK(dst[576 * 1440 + 1] == 0x10);       /* tail: Y */
    CHECK(dst[607 * 1440 + 1439] == 0x10);
}

int main(void)
{
    (void)unused_fns;
    test_rgb();
    test_modes();
    test_transform_640();
    test_transform_vbi_tail();

    if (failures) {
        fprintf(stderr, "test-webcam-shared: %d FAILURE(S)\n", failures);
        return 1;
    }
    fprintf(stderr, "test-webcam-shared: all passed\n");
    return 0;
}
