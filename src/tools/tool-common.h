/* SPDX-License-Identifier: GPL-2.0-only OR BSD-3-Clause */
/*
 * tool-common.h — status reporting shared by the libgvusb2 front-end
 * tools (gvusb2-capture, gvusb2-webcam). Header-only, all static.
 */
#ifndef TOOL_COMMON_H
#define TOOL_COMMON_H

#include <stdio.h>

#include "../libgvusb2/gvusb2.h"

/* short signal state for stats lines: "ok", "unlocked", "none", "?" */
static const char *signal_word(gvusb2_ctx *ctx, gvusb2_signal *sig)
{
    if (gvusb2_get_signal(ctx, sig) != GVUSB2_OK)
        return "?";
    if (!sig->present)
        return "none";
    return sig->locked ? "ok" : "unlocked";
}

/* one-shot check after stream start: warn about no / mismatched signal */
static void warn_signal(const char *prog, gvusb2_ctx *ctx,
                        gvusb2_standard std)
{
    gvusb2_signal sig;
    const char *w = signal_word(ctx, &sig);

    if (w[0] == '?')
        return;
    if (!sig.present)
        fprintf(stderr, "%s: WARNING: no video signal on the selected "
                        "input — output will be black/free-running\n", prog);
    else if (!sig.locked)
        fprintf(stderr, "%s: WARNING: video present but sync not locked "
                        "(STATUS1=0x%02x)\n", prog, sig.raw);
    else if (sig.is_50hz != (std == GVUSB2_PAL))
        fprintf(stderr, "%s: WARNING: source looks like %s but capturing "
                        "as %s — try %s\n", prog,
                sig.is_50hz ? "50 Hz (PAL)" : "60 Hz (NTSC)",
                std == GVUSB2_PAL ? "PAL" : "NTSC",
                sig.is_50hz ? "--pal" : "--ntsc");
}

static const char *std_name(gvusb2_standard s)
{
    return s == GVUSB2_NTSC ? "NTSC" : "PAL";
}

/*
 * Auto standard at start-up: after gvusb2_setup(ctx, *std, ...), detect
 * the source and switch the device to it. With no signal, keep *std and
 * say so. Returns 0, or -1 if switching failed.
 */
static int auto_standard(const char *prog, gvusb2_ctx *ctx,
                         gvusb2_standard *std)
{
    gvusb2_standard found;
    int r = gvusb2_detect_standard(ctx, 1500, &found);

    if (r == GVUSB2_ERR_NO_SIGNAL) {
        fprintf(stderr, "%s: auto: no signal yet — starting as %s "
                        "(will switch when a source appears)\n",
                prog, std_name(*std));
        return 0;
    }
    if (r) {
        fprintf(stderr, "%s: auto: detection failed: %s (%s)\n", prog,
                gvusb2_strerror(r), gvusb2_last_error(ctx));
        return -1;
    }
    fprintf(stderr, "%s: auto: detected %s source\n", prog,
            std_name(found));
    if (found != *std) {
        r = gvusb2_set_standard(ctx, found);
        if (r) {
            fprintf(stderr, "%s: switching to %s failed: %s (%s)\n", prog,
                    std_name(found), gvusb2_strerror(r),
                    gvusb2_last_error(ctx));
            return -1;
        }
        *std = found;
    }
    return 0;
}

/*
 * Mid-stream standard watch. Call once per poll while streaming; returns
 * 1 (and sets *now) once a locked source of the other standard has been
 * seen on 'need' consecutive polls — debounced so a source glitch or a
 * cable swap in progress does not trigger a reconfigure.
 */
struct std_watch {
    int mismatches;
};

static int std_changed(gvusb2_ctx *ctx, gvusb2_standard cur,
                       struct std_watch *w, int need, gvusb2_standard *now)
{
    gvusb2_signal sig;

    if (gvusb2_get_signal(ctx, &sig) != GVUSB2_OK || !sig.locked ||
        sig.is_50hz == (cur == GVUSB2_PAL)) {
        w->mismatches = 0;
        return 0;
    }
    if (++w->mismatches < need)
        return 0;
    w->mismatches = 0;
    *now = sig.is_50hz ? GVUSB2_PAL : GVUSB2_NTSC;
    return 1;
}

/* returns nonzero (after printing why) if the stream has died */
static int stream_dead(const char *prog, gvusb2_ctx *ctx)
{
    int r = gvusb2_check_stream(ctx);

    if (r == GVUSB2_OK)
        return 0;
    fprintf(stderr, "%s: %s (%s) — stopping\n", prog, gvusb2_strerror(r),
            gvusb2_last_error(ctx));
    return 1;
}

#endif /* TOOL_COMMON_H */
