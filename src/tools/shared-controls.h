/* SPDX-License-Identifier: GPL-2.0-only OR BSD-3-Clause */
/*
 * shared-controls.h — the device controls and signal status shared between
 * programs, for userspace capture on macOS (and Linux without the kernel
 * driver). Header-only, all static.
 *
 * The stick is owned by one process at a time (the one capturing), but
 * other programs show and set its controls (vrecord's Device controls
 * panel) without opening it. As the Windows filter does with the registry
 * (src/windows/dshow/controls.h), they meet in two small files:
 *
 *   controls  input=composite|svideo, brightness, contrast, saturation,
 *             hue, sharpness (key=value lines). Written by any program
 *             (whole file, renamed into place); the capturing process
 *             reads it at start and applies changes within 250 ms.
 *             Persistent: it is the device's settings.
 *   status    written by the capturing process every 250 ms, and once
 *             more when it stops (streaming=0): time_ms (wall clock), pid,
 *             streaming, standard (pal|ntsc), input, present, locked,
 *             is50hz, raw (TW9910 STATUS1), frames, missing. Readers treat
 *             it as current for 3 s after time_ms.
 *
 * Folder: ~/Library/Application Support/GV-USB2-Universal (macOS),
 * ${XDG_CONFIG_HOME:-~/.config}/gvusb2-universal (elsewhere), or
 * GVUSB2_SHARED_DIR when set (tests). Windows uses the registry (the
 * DirectShow filter) and has none of this here.
 */
#ifndef SHARED_CONTROLS_H
#define SHARED_CONTROLS_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../libgvusb2/gvusb2.h"

#define SC_COUNT 5   /* brightness, contrast, saturation, hue, sharpness */

static const char *const sc_names[SC_COUNT] = {
    "brightness", "contrast", "saturation", "hue", "sharpness"
};
/* the library's calibrated defaults (gvusb2.h, procamp) */
static const int sc_defaults[SC_COUNT] = { 128, 100, 128, 128, 0 };
static const int sc_max[SC_COUNT] = { 255, 255, 255, 255, 15 };

struct shared_controls {
    gvusb2_input input;
    int v[SC_COUNT];
};

static void sc_set_defaults(struct shared_controls *c)
{
    int i;

    c->input = GVUSB2_COMPOSITE;
    for (i = 0; i < SC_COUNT; i++)
        c->v[i] = sc_defaults[i];
}

static int sc_apply(gvusb2_ctx *ctx, int which, int value)
{
    switch (which) {
    case 0: return gvusb2_set_brightness(ctx, value);
    case 1: return gvusb2_set_contrast(ctx, value);
    case 2: return gvusb2_set_saturation(ctx, value);
    case 3: return gvusb2_set_hue(ctx, value);
    case 4: return gvusb2_set_sharpness(ctx, value);
    }
    return GVUSB2_ERR_INVALID;
}

#ifdef _WIN32

static int sc_load(struct shared_controls *c)
{
    sc_set_defaults(c);
    return -1;
}

struct sc_status {
    int streaming, standard_pal, input_svideo, present, locked, is50hz;
    unsigned raw;
    unsigned long long frames, missing;
};

static void sc_publish(const struct sc_status *s) { (void)s; }

#else

#include <errno.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

/* the folder, created if missing; 0 on success */
static int sc_dir(char *out, size_t size)
{
    static char made[1024];   /* the folder once created: polled often */
    const char *home = getenv("HOME");
    const char *dir = getenv("GVUSB2_SHARED_DIR");
    char path[1024];
    size_t i;

    if (made[0]) {
        snprintf(out, size, "%s", made);
        return 0;
    }
    if (dir && *dir)
        snprintf(path, sizeof(path), "%s", dir);
    else if (!home || !*home)
        return -1;
#ifdef __APPLE__
    else
        snprintf(path, sizeof(path), "%s/Library/Application Support/GV-USB2-Universal", home);
#else
    else {
        const char *xdg = getenv("XDG_CONFIG_HOME");
        if (xdg && *xdg)
            snprintf(path, sizeof(path), "%s/gvusb2-universal", xdg);
        else
            snprintf(path, sizeof(path), "%s/.config/gvusb2-universal", home);
    }
#endif
    /* mkdir -p */
    for (i = 1; path[i]; i++) {
        if (path[i] == '/') {
            path[i] = 0;
            mkdir(path, 0755);
            path[i] = '/';
        }
    }
    if (mkdir(path, 0755) != 0 && errno != EEXIST)
        return -1;
    snprintf(made, sizeof(made), "%s", path);
    snprintf(out, size, "%s", path);
    return 0;
}

/* the saved controls over the defaults; 0 if the file was read */
static int sc_load(struct shared_controls *c)
{
    char dir[1024], path[1100], line[256];
    FILE *f;

    sc_set_defaults(c);
    if (sc_dir(dir, sizeof(dir)))
        return -1;
    snprintf(path, sizeof(path), "%s/controls", dir);
    f = fopen(path, "r");
    if (!f)
        return -1;
    while (fgets(line, sizeof(line), f)) {
        char *eq = strchr(line, '=');
        char *val;
        int i;

        if (!eq)
            continue;
        *eq = 0;
        val = eq + 1;
        val[strcspn(val, "\r\n")] = 0;
        if (!strcmp(line, "input")) {
            c->input = !strcmp(val, "svideo") ? GVUSB2_SVIDEO
                                              : GVUSB2_COMPOSITE;
            continue;
        }
        for (i = 0; i < SC_COUNT; i++) {
            if (!strcmp(line, sc_names[i])) {
                int v = atoi(val);
                c->v[i] = v < 0 ? 0 : v > sc_max[i] ? sc_max[i] : v;
            }
        }
    }
    fclose(f);
    return 0;
}

struct sc_status {
    int streaming, standard_pal, input_svideo, present, locked, is50hz;
    unsigned raw;
    unsigned long long frames, missing;
};

/* the status file, whole (written beside it, then renamed into place) */
static void sc_publish(const struct sc_status *s)
{
    char dir[1024], tmp[1100], path[1100];
    struct timeval tv;
    FILE *f;

    if (sc_dir(dir, sizeof(dir)))
        return;
    snprintf(path, sizeof(path), "%s/status", dir);
    snprintf(tmp, sizeof(tmp), "%s/.status.%ld", dir, (long)getpid());
    f = fopen(tmp, "w");
    if (!f)
        return;
    gettimeofday(&tv, NULL);
    fprintf(f,
            "time_ms=%lld\npid=%ld\nstreaming=%d\nstandard=%s\ninput=%s\n"
            "present=%d\nlocked=%d\nis50hz=%d\nraw=0x%02x\nframes=%llu\n"
            "missing=%llu\n",
            (long long)tv.tv_sec * 1000 + tv.tv_usec / 1000, (long)getpid(),
            s->streaming, s->standard_pal ? "pal" : "ntsc",
            s->input_svideo ? "svideo" : "composite", s->present,
            s->locked, s->is50hz, s->raw, s->frames, s->missing);
    if (fclose(f) == 0)
        rename(tmp, path);
    else
        unlink(tmp);
}

#endif /* _WIN32 */

#endif /* SHARED_CONTROLS_H */
