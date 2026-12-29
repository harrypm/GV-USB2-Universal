// SPDX-License-Identifier: GPL-3.0-or-later
//
// gvusb2-dshow: media types and stream caps (see formats.h).
#include "formats.h"

#include <d3d9.h>   // dxva2api.h needs D3DFORMAT / D3DPOOL
#include <dxva2api.h>

#include <cstdlib>

namespace gv {

static const DWORD FOURCC_UYVY = MAKEFOURCC('U', 'Y', 'V', 'Y');
static const DWORD FOURCC_YUY2 = MAKEFOURCC('Y', 'U', 'Y', '2');

// order matters: GetStreamCaps index; ffmpeg takes the first VIH2 match.
// The VBI frames come after every plain type: an application that asks
// for a pixel format and no size must get the picture, not the VBI frame.
static const VideoMode kModes[] = {
    {GVUSB2_PAL, false, true},         {GVUSB2_NTSC, false, true},
    {GVUSB2_PAL, true, true},          {GVUSB2_NTSC, true, true},
    {GVUSB2_PAL, false, false},        {GVUSB2_NTSC, false, false},
    {GVUSB2_PAL, true, false},         {GVUSB2_NTSC, true, false},
    {GVUSB2_PAL, false, true, true},   {GVUSB2_NTSC, false, true, true},
    {GVUSB2_PAL, true, true, true},    {GVUSB2_NTSC, true, true, true},
    {GVUSB2_PAL, false, false, true},  {GVUSB2_NTSC, false, false, true},
    {GVUSB2_PAL, true, false, true},   {GVUSB2_NTSC, true, false, true},
};

int videoModeCount()
{
    return (int)(sizeof(kModes) / sizeof(kModes[0]));
}

VideoMode videoModeAt(int i)
{
    return kModes[i];
}

VideoMode videoModeAt(int i, gvusb2_standard first)
{
    VideoMode m = kModes[i];   // pairs: PAL, NTSC
    if (first == GVUSB2_NTSC)
        m.std = m.std == GVUSB2_PAL ? GVUSB2_NTSC : GVUSB2_PAL;
    return m;
}

const char *stdName(gvusb2_standard std)
{
    return std == GVUSB2_NTSC ? "NTSC" : "PAL";
}

int videoHeight(gvusb2_standard std, bool vbi)
{
    return (std == GVUSB2_NTSC ? 480 : 576) + (vbi ? GVUSB2_VBI_ROWS : 0);
}

// bits per second of the raw frames (16 bits a pixel)
static unsigned long long videoBitrate(const VideoMode &m)
{
    const unsigned long long px = 720ull * (unsigned long long)videoHeight(m.std, m.vbi) * 16ull;
    return m.std == GVUSB2_NTSC ? px * 30000ull / 1001ull : px * 25ull;
}

/*
 * Picture aspect of the whole frame. The pixels keep their shape (PAL
 * 16:15, NTSC 8:9), so the VBI rows make the frame taller: PAL 720x608 is
 * 720*16/15 : 608 = 768:608 = 24:19, NTSC 720x512 is 640:512 = 5:4.
 */
static void pictureAspect(const VideoMode &m, DWORD *x, DWORD *y)
{
    if (!m.vbi) {
        *x = 4;
        *y = 3;
    } else if (m.std == GVUSB2_NTSC) {
        *x = 5;
        *y = 4;
    } else {
        *x = 24;
        *y = 19;
    }
}

REFERENCE_TIME videoPeriod(gvusb2_standard std)
{
    return std == GVUSB2_NTSC ? 333667 : 400000;   // 1001/30000 s, 1/25 s
}

/*
 * ffmpeg turns -framerate into 1e7 * den / num with integer division:
 * 30000/1001 -> 333666, "29.97" -> 333667. Both must fall inside
 * [MinFrameInterval, MaxFrameInterval] or ffmpeg skips the mode.
 */
static void periodRange(gvusb2_standard std, LONGLONG *lo, LONGLONG *hi)
{
    if (std == GVUSB2_NTSC) {
        *lo = 333666;
        *hi = 333667;
    } else {
        *lo = *hi = 400000;
    }
}

static DWORD colourFlags(gvusb2_standard std)
{
    // ffmpeg reads these from dwControlFlags as a DXVA2_ExtendedFormat
    // whose low 8 bits (SampleFormat) carry the AMCONTROL_* flags
    DXVA2_ExtendedFormat ef;
    ef.value = 0;
    ef.SampleFormat = AMCONTROL_USED | AMCONTROL_COLORINFO_PRESENT;
    ef.VideoChromaSubsampling = DXVA2_VideoChromaSubsampling_MPEG2;   // co-sited left
    ef.NominalRange = DXVA2_NominalRange_16_235;
    ef.VideoTransferMatrix = DXVA2_VideoTransferMatrix_BT601;
    ef.VideoLighting = DXVA2_VideoLighting_dim;
    ef.VideoPrimaries = std == GVUSB2_NTSC ? DXVA2_VideoPrimaries_SMPTE170M
                                           : DXVA2_VideoPrimaries_BT470_2_SysBG;
    ef.VideoTransferFunction = DXVA2_VideoTransFunc_709;
    return ef.value;
}

static void fillBih(const VideoMode &m, BITMAPINFOHEADER *b)
{
    const int h = videoHeight(m.std, m.vbi);

    ZeroMemory(b, sizeof(*b));
    b->biSize = sizeof(BITMAPINFOHEADER);
    b->biWidth = 720;
    b->biHeight = h;   // YUV: top-down whatever the sign
    b->biPlanes = 1;
    b->biBitCount = 16;
    b->biCompression = m.yuy2 ? FOURCC_YUY2 : FOURCC_UYVY;
    b->biSizeImage = 720u * (DWORD)h * 2u;
}

HRESULT fillVideoType(const VideoMode &m, AM_MEDIA_TYPE *mt)
{
    const int h = videoHeight(m.std, m.vbi);
    const DWORD bitrate = (DWORD)videoBitrate(m);

    ZeroMemory(mt, sizeof(*mt));
    mt->majortype = MEDIATYPE_Video;
    mt->subtype = m.yuy2 ? MEDIASUBTYPE_YUY2 : MEDIASUBTYPE_UYVY;
    mt->bFixedSizeSamples = TRUE;
    mt->bTemporalCompression = FALSE;
    mt->lSampleSize = 720u * (ULONG)h * 2u;

    if (m.vih2) {
        auto *v = static_cast<VIDEOINFOHEADER2 *>(CoTaskMemAlloc(sizeof(VIDEOINFOHEADER2)));
        if (!v)
            return E_OUTOFMEMORY;
        ZeroMemory(v, sizeof(*v));
        v->dwBitRate = bitrate;
        v->AvgTimePerFrame = videoPeriod(m.std);
        v->dwInterlaceFlags = AMINTERLACE_IsInterlaced | AMINTERLACE_Field1First |
                              AMINTERLACE_FieldPatBothRegular |
                              AMINTERLACE_DisplayModeBobOrWeave;
        pictureAspect(m, &v->dwPictAspectRatioX, &v->dwPictAspectRatioY);
        v->dwControlFlags = colourFlags(m.std);
        fillBih(m, &v->bmiHeader);
        mt->formattype = FORMAT_VideoInfo2;
        mt->cbFormat = sizeof(VIDEOINFOHEADER2);
        mt->pbFormat = reinterpret_cast<BYTE *>(v);
    } else {
        auto *v = static_cast<VIDEOINFOHEADER *>(CoTaskMemAlloc(sizeof(VIDEOINFOHEADER)));
        if (!v)
            return E_OUTOFMEMORY;
        ZeroMemory(v, sizeof(*v));
        v->dwBitRate = bitrate;
        v->AvgTimePerFrame = videoPeriod(m.std);
        fillBih(m, &v->bmiHeader);
        mt->formattype = FORMAT_VideoInfo;
        mt->cbFormat = sizeof(VIDEOINFOHEADER);
        mt->pbFormat = reinterpret_cast<BYTE *>(v);
    }
    return S_OK;
}

void fillVideoCaps(const VideoMode &m, VIDEO_STREAM_CONFIG_CAPS *c)
{
    const int h = videoHeight(m.std, m.vbi);
    const LONG bps = (LONG)videoBitrate(m);

    ZeroMemory(c, sizeof(*c));
    c->guid = m.vih2 ? FORMAT_VideoInfo2 : FORMAT_VideoInfo;
    c->VideoStandard = m.std == GVUSB2_NTSC ? AnalogVideo_NTSC_M : AnalogVideo_PAL_B;
    c->InputSize.cx = 720;
    c->InputSize.cy = h;
    c->MinCroppingSize = c->MaxCroppingSize = c->InputSize;
    c->CropGranularityX = c->CropGranularityY = 1;
    c->CropAlignX = c->CropAlignY = 1;
    c->MinOutputSize = c->MaxOutputSize = c->InputSize;
    c->OutputGranularityX = c->OutputGranularityY = 1;
    periodRange(m.std, &c->MinFrameInterval, &c->MaxFrameInterval);
    c->MinBitsPerSecond = c->MaxBitsPerSecond = bps;
}

bool matchVideoType(const AM_MEDIA_TYPE *mt, VideoMode *out)
{
    const BITMAPINFOHEADER *b = nullptr;
    REFERENCE_TIME period = 0;
    VideoMode m{};

    if (!mt || mt->majortype != MEDIATYPE_Video)
        return false;
    if (mt->subtype == MEDIASUBTYPE_UYVY)
        m.yuy2 = false;
    else if (mt->subtype == MEDIASUBTYPE_YUY2)
        m.yuy2 = true;
    else
        return false;

    if (mt->formattype == FORMAT_VideoInfo2 && mt->pbFormat &&
        mt->cbFormat >= sizeof(VIDEOINFOHEADER2)) {
        auto *v = reinterpret_cast<const VIDEOINFOHEADER2 *>(mt->pbFormat);
        b = &v->bmiHeader;
        period = v->AvgTimePerFrame;
        m.vih2 = true;
    } else if (mt->formattype == FORMAT_VideoInfo && mt->pbFormat &&
               mt->cbFormat >= sizeof(VIDEOINFOHEADER)) {
        auto *v = reinterpret_cast<const VIDEOINFOHEADER *>(mt->pbFormat);
        b = &v->bmiHeader;
        period = v->AvgTimePerFrame;
        m.vih2 = false;
    } else {
        return false;
    }

    if (b->biWidth != 720 || b->biBitCount != 16 ||
        b->biCompression != (m.yuy2 ? FOURCC_YUY2 : FOURCC_UYVY))
        return false;
    switch (std::abs(b->biHeight)) {
    case 576: m.std = GVUSB2_PAL; break;
    case 480: m.std = GVUSB2_NTSC; break;
    case 576 + GVUSB2_VBI_ROWS: m.std = GVUSB2_PAL; m.vbi = true; break;    // 608
    case 480 + GVUSB2_VBI_ROWS: m.std = GVUSB2_NTSC; m.vbi = true; break;   // 512
    default: return false;
    }
    if (period) {   // 0 = unspecified
        LONGLONG lo, hi;
        periodRange(m.std, &lo, &hi);
        if (period < lo || period > hi)
            return false;
    }
    if (out)
        *out = m;
    return true;
}

static WAVEFORMATEX audioFormat()
{
    WAVEFORMATEX w;
    ZeroMemory(&w, sizeof(w));
    w.wFormatTag = WAVE_FORMAT_PCM;
    w.nChannels = GVUSB2_AUDIO_CHANNELS;
    w.nSamplesPerSec = GVUSB2_AUDIO_RATE;
    w.wBitsPerSample = 16;
    w.nBlockAlign = GVUSB2_AUDIO_FRAME;
    w.nAvgBytesPerSec = GVUSB2_AUDIO_RATE * GVUSB2_AUDIO_FRAME;
    w.cbSize = 0;
    return w;
}

HRESULT fillAudioType(AM_MEDIA_TYPE *mt)
{
    auto *w = static_cast<WAVEFORMATEX *>(CoTaskMemAlloc(sizeof(WAVEFORMATEX)));
    if (!w)
        return E_OUTOFMEMORY;
    *w = audioFormat();
    ZeroMemory(mt, sizeof(*mt));
    mt->majortype = MEDIATYPE_Audio;
    mt->subtype = MEDIASUBTYPE_PCM;
    mt->bFixedSizeSamples = TRUE;
    mt->bTemporalCompression = FALSE;
    mt->lSampleSize = GVUSB2_AUDIO_FRAME;
    mt->formattype = FORMAT_WaveFormatEx;
    mt->cbFormat = sizeof(WAVEFORMATEX);
    mt->pbFormat = reinterpret_cast<BYTE *>(w);
    return S_OK;
}

void fillAudioCaps(AUDIO_STREAM_CONFIG_CAPS *c)
{
    ZeroMemory(c, sizeof(*c));
    c->guid = MEDIATYPE_Audio;
    c->MinimumChannels = c->MaximumChannels = GVUSB2_AUDIO_CHANNELS;
    c->ChannelsGranularity = 1;
    c->MinimumBitsPerSample = c->MaximumBitsPerSample = 16;
    c->BitsPerSampleGranularity = 16;
    c->MinimumSampleFrequency = c->MaximumSampleFrequency = GVUSB2_AUDIO_RATE;
    c->SampleFrequencyGranularity = 1;
}

bool matchAudioType(const AM_MEDIA_TYPE *mt)
{
    if (!mt || mt->majortype != MEDIATYPE_Audio || mt->subtype != MEDIASUBTYPE_PCM ||
        mt->formattype != FORMAT_WaveFormatEx || !mt->pbFormat ||
        mt->cbFormat < 16 /* PCMWAVEFORMAT */)
        return false;
    auto *w = reinterpret_cast<const WAVEFORMATEX *>(mt->pbFormat);
    return w->wFormatTag == WAVE_FORMAT_PCM && w->nChannels == GVUSB2_AUDIO_CHANNELS &&
           w->nSamplesPerSec == GVUSB2_AUDIO_RATE && w->wBitsPerSample == 16;
}

bool partialMatch(const AM_MEDIA_TYPE *ours, const AM_MEDIA_TYPE *want)
{
    if (!want)
        return true;
    if (want->majortype != GUID_NULL && want->majortype != ours->majortype)
        return false;
    if (want->subtype != GUID_NULL && want->subtype != ours->subtype)
        return false;
    if (want->formattype != GUID_NULL) {
        if (want->formattype != ours->formattype)
            return false;
        // a format block too: it must describe the same mode
        if (want->pbFormat && want->cbFormat) {
            if (ours->majortype == MEDIATYPE_Video) {
                VideoMode a, b;
                return matchVideoType(ours, &a) && matchVideoType(want, &b) &&
                       a.std == b.std && a.yuy2 == b.yuy2 && a.vbi == b.vbi;
            }
            return matchAudioType(want);
        }
    }
    return true;
}

}  // namespace gv
