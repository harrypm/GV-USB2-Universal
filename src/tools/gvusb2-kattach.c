/* SPDX-License-Identifier: GPL-2.0-only OR BSD-3-Clause */
/*
 * gvusb2-kattach — give the GV-USB2 back to the in-kernel driver
 * (reference gvusb2-video/gvusb2-sound) after a userspace session.
 * Uses usbfs CONNECT via libusb_attach_kernel_driver(); needs only
 * access to the usbfs node (udev rule), not root.
 *
 *   gvusb2-kattach          attach all interfaces
 *   gvusb2-kattach --reset  USB port reset instead (re-enumerate + rebind)
 */
#include <stdio.h>
#include <string.h>
#include <libusb.h>

int main(int argc, char **argv)
{
    libusb_context *ctx;
    libusb_device_handle *dh;
    int i, r, do_reset = (argc > 1 && !strcmp(argv[1], "--reset"));

    if (libusb_init(&ctx)) return 1;
    dh = libusb_open_device_with_vid_pid(ctx, 0x04bb, 0x0532);
    if (!dh) { fprintf(stderr, "device not found / no permission\n"); return 1; }

    if (do_reset) {
        r = libusb_reset_device(dh);
        fprintf(stderr, "reset: %s\n", libusb_error_name(r));
    } else {
        for (i = 0; i < 3; i++) {
            r = libusb_kernel_driver_active(dh, i);
            if (r == 1) { fprintf(stderr, "if%d: kernel driver already active\n", i); continue; }
            r = libusb_attach_kernel_driver(dh, i);
            fprintf(stderr, "if%d: attach -> %s\n", i, libusb_error_name(r));
        }
    }
    libusb_close(dh);
    libusb_exit(ctx);
    return 0;
}
