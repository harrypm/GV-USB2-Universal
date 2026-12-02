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
