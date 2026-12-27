#include <stdio.h>
#include <libusb-1.0/libusb.h>
int main(void)
{
    libusb_context *ctx = NULL;
    libusb_device_handle *h;
    int r;
    if (libusb_init(&ctx)) return 1;
    h = libusb_open_device_with_vid_pid(ctx, 0x04bb, 0x0532);
    if (!h) { fprintf(stderr, "open failed\n"); return 1; }
    r = libusb_reset_device(h);
    fprintf(stderr, "libusb_reset_device: %s\n", libusb_error_name(r));
    libusb_close(h);
    libusb_exit(ctx);
    return r ? 2 : 0;
}