GV-USB2-Universal @VERSION@ for Windows (64-bit)
================================================

Open-source driver for the I-O DATA GV-USB2 analog video capture stick. It adds
two DirectShow capture devices that any capture program can use:

  GV-USB2        video, with two inputs: Composite (yellow RCA) and S-Video
  GV-USB2 Audio  stereo line input, PCM 48 kHz 16-bit

Video: 720x576 at 25 fps (PAL) or 720x480 at 29.97 fps (NTSC), UYVY 4:2:2 as the
stick delivers it (or YUY2), interlaced, top field first.

Full guide:
https://github.com/harrypm/GV-USB2-Universal/blob/v@VERSION@/docs/INSTALL-WINDOWS.md


Requirements
------------
- 64-bit Windows 10 or 11 (tested on Windows 10, build 19045).
- A USB 2.0 port on the computer, not a hub.
- Administrator rights once, for step 1.
- NOT the official I-O DATA driver: it owns the same USB interfaces. Uninstall it first.


1. Bind the USB drivers (once per stick and USB port)
-----------------------------------------------------
With Zadig 2.9 or newer (https://zadig.akeo.ie/), run as administrator:
- Options > List All Devices.
- "I-O DATA GV-USB2 (Interface 0)" (USB ID 04BB 0532 00): choose libusbK and
  click Install Driver (or Replace Driver).
- "I-O DATA GV-USB2 (Interface 2)" (USB ID 04BB 0532 02): choose WinUSB and
  click Install Driver. This is the audio.
- Leave Interface 1 alone.
Interface 0 needs libusbK: WinUSB cannot start there (Device Manager code 10).


2. Install the capture devices (for your user, no admin)
--------------------------------------------------------
In PowerShell, in this folder:

  powershell -ExecutionPolicy Bypass -File .\install-windows.ps1

This copies the two programs to %LOCALAPPDATA%\Programs\GV-USB2-Universal and
registers the devices. For all users instead: an elevated PowerShell and -Machine
(installs to %ProgramFiles%\GV-USB2-Universal).


3. Check
--------
  powershell -ExecutionPolicy Bypass -File .\install-windows.ps1 -Check

It reports the installed files, the registered devices and the USB driver on
Interface 0 and Interface 2. It changes nothing.


Capture
-------
Vrecord 1.2.0 or newer (https://github.com/harrypm/vrecord/releases): Input Mode
UVC, video device GV-USB2 (choosing it selects GV-USB2 Audio), Input Composite or
S-Video under Device controls.

ffmpeg:
  ffmpeg -f dshow -video_size 720x576 -framerate 25 -pixel_format uyvy422 ^
         -i video="GV-USB2":audio="GV-USB2 Audio" -c:v ffv1 -level 3 -c:a pcm_s16le capture.mkv
For NTSC: -video_size 720x480 -framerate 30000/1001

One program at a time: a second one gets "device busy".

The audio is locked to the video clock (on by default), so long captures hold
sync. To turn it off:
  reg add "HKCU\Software\GV-USB2-Universal" /v AudioLock /t REG_DWORD /d 0 /f

Log: %LOCALAPPDATA%\GV-USB2-Universal\gvusb2-dshow.log


Update and uninstall
--------------------
Update: close every program using the GV-USB2, then run install-windows.ps1 from
the newer version's folder. The USB driver binding from step 1 stays.

Uninstall:
  powershell -ExecutionPolicy Bypass -File .\install-windows.ps1 -Uninstall
The libusbK / WinUSB binding from step 1 stays; to remove it too, uninstall the two
GV-USB2 interfaces in Device Manager with "Delete the driver software" ticked.


Files
-----
  gvusb2-dshow.dll     the two DirectShow capture devices
  gvusb2-capture.exe   captures from the stick directly, without DirectShow
  install-windows.ps1  install, check, uninstall
  SHA256SUMS.txt       checksums of these files
  LICENSE.txt          GNU General Public License version 3
  LICENSE-libusb.txt   GNU Lesser General Public License version 2.1


Licence and source code
-----------------------
GV-USB2-Universal is free software under the GNU General Public License,
version 3 or (at your option) any later version (LICENSE.txt). It comes with
NO WARRANTY. Source code of this version:
https://github.com/harrypm/GV-USB2-Universal/tree/v@VERSION@

Both programs contain libusb 1.0.30 (https://libusb.info/, LGPL-2.1-or-later,
LICENSE-libusb.txt), linked statically, with the patch
packaging/windows/libusb-1.0.30-composite-subapi.patch from the source above.
The libusb source used, libusb-1.0.30.tar.bz2, is on the release page:
https://github.com/harrypm/GV-USB2-Universal/releases/tag/v@VERSION@