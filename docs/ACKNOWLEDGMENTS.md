# Acknowledgments

- **Isaac Lozano**: the 2019 Linux kernel driver
  ([GV-USB2-Driver](https://github.com/Isaac-Lozano/GV-USB2-Driver)) whose source
  provided the complete, verified device protocol used by this project.
- **The Linux kernel's `tw9910` and `stk1160` drivers** and their authors: the decoder's
  register behaviour, and the structure the kernel driver here follows.
- **The GV-USB2 user community** (aaproductions.net, the iotku guide, VideoHelp forum
  members), who documented the official Windows driver's behaviour and quirks.
- **Colin Braun**: Rust kernel driver RFC work for this device (2026).
- **[libusb](https://libusb.info/)**: the USB access under the Windows and macOS drivers
  and the command-line tools.
- **[Vrecord](https://github.com/amiaopensource/vrecord)** and its maintainers at AMIA
  Open Source: the capture software that the
  [Vrecord builds used with this driver](https://github.com/harrypm/vrecord) come from.

Every existing driver and software option that was looked at, with links:
[research/existing-drivers.md](research/existing-drivers.md). Licences:
[LICENSING.md](LICENSING.md).
