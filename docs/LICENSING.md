# Licensing

GV-USB2-Universal, Copyright (c) 2026 the GV-USB2-Universal authors.

## The project: GPL version 3 or later

This program is free software: you can redistribute it and/or modify it under the terms
of the GNU General Public License as published by the Free Software Foundation, either
version 3 of the License, or (at your option) any later version
(`GPL-3.0-or-later`). The full text is in [LICENSE](../LICENSE).

This program is distributed in the hope that it will be useful, but WITHOUT ANY
WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A
PARTICULAR PURPOSE. See the GNU General Public License for more details.

## The Linux kernel driver: GPL version 2 or later

The kernel driver in `src/linux/` is licensed under the GNU General Public License,
version 2 of the License, or (at your option) any later version (`GPL-2.0-or-later`).
The text of version 2 is in [src/linux/LICENSE](../src/linux/LICENSE).

The reason: the Linux kernel is GPL version 2 only and does not load modules that are
GPL version 3 only. The driver therefore carries the version 2 grant as well, and
declares `MODULE_LICENSE("GPL")`.

## Per file

Each source file names its licence in an `SPDX-License-Identifier` line.

## Where the device protocol comes from

The device protocol (USB control transfers, register values, programming sequences)
was derived from:

- [GV-USB2-Driver](https://github.com/Isaac-Lozano/GV-USB2-Driver) by Isaac Lozano,
  Copyright (c) 2019 Isaac Lozano, dual-licensed BSD 3-Clause / GPL version 2.
- The mainline Linux `tw9910` driver (GPL version 2), Copyright Renesas / Kuninori
  Morimoto / Jacopo Mondi.

The structure of the Linux kernel driver follows the mainline Linux `stk1160` driver.
Details: [hardware/usb-protocol-notes.md](hardware/usb-protocol-notes.md).

## Third-party software in the builds

- [libusb](https://libusb.info/), LGPL version 2.1 or later. The Windows build and the
  macOS camera extension link it statically. The Windows build applies the patch in
  `packaging/windows/`.

## Vrecord

[Vrecord](https://github.com/harrypm/vrecord) is a separate project with its own
licence. Nothing of it is included here.

People and projects this work builds on: [ACKNOWLEDGMENTS.md](ACKNOWLEDGMENTS.md).
