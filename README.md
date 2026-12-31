# XvYuvEditor

Plays, converts and exports YUV video on Windows and Linux. Reads YUV files in 213 formats and
every media file that FFmpeg or VLC can open, and writes any frame or range of frames as any of
these formats.

![XvYuvEditor with an HDR video, source and result side by side](docs/screenshot.png)

- **Formats**: planar, semi-planar, packed, bit-packed, tiled and monochrome, 4:4:4 to 4:1:0, 8 to
  16 bit, little and big endian, with and without alpha
- **Playback** in the window, frame by frame or in time, with a marked range that repeats
- **Crop** with the mouse or by numbers, **scale** with five filters
- **8, 10, 12, 14 and 16 bit** with rounding, ordered dithering or error diffusion
- **SDR and HDR**: HDR10 (PQ) and HLG to SDR with tone mapping, SDR to HDR, PQ to HLG and back, and
  between BT.601, BT.709 and BT.2020
- **Source, result or both** with a movable line, single planes, and the values of every pixel

## Using it

| | |
|---|---|
| Open | Ctrl+O, or drop a file on the window. A YUV file opens at once if its name says what it is, such as `crew_704x576_30fps_nv12.yuv`; otherwise a window asks for the size and format and shows how it looks |
| Play, step | Space, Left and Right, with Shift 10 frames |
| Mark a range | I and O at the first and last frame, X removes the marks |
| Compare | F1 source, F2 both, F3 result |
| Planes | Y, U, V, A; C for the colour picture |
| Zoom | Mouse wheel, 1 for original size, F to fit, P for the values of the pixels |
| Export | Ctrl+E: current frame, marked range or everything; one `.yuv`, a `.y4m`, or one file per frame |

Exported files get names that contain the size, frame rate, format and colours, so that they open
without questions later. A YUV file itself does not store any of this, and Y4M does not store whether
it is HDR. So do not remove this part of the name.

**While playing**, colours are only converted for what the window shows, and not larger than on the
screen, so that 4K HDR plays in time. A paused picture and exported files are always complete. If the
picture is shown smaller than it is, the values of the pixels appear when it is paused.

**There is no sound**, and YUV files have no timestamps: a video with a variable frame rate is
exported with every frame once.

### How media files are read

FFmpeg is used for everything it can open. Every frame is reached exactly, also in files with B
frames, open GOPs and edit lists, because all packets are looked at when the file is opened. That
includes files that make it difficult:

- Recordings that were put together, where the time starts again: every part is there.
- Recordings that begin in the middle of a video: they start with the first frame that can be decoded.
- AVI and VOB files, which do not store the time of every frame, and H.264 with one packet per field.
- Old formats that call every frame a key frame although it only has the changes. They are decoded from
  the start for every jump backwards, which takes longer.

libVLC is used for the rest: discs, network streams, playlists, archives, cameras. It cannot go
to an exact frame, so it plays the video once and the decoded pictures are kept in a temporary file.
**File > Import with libVLC** does this for a part of a video or with options of VLC. Please note:

- It takes as long as the video. At a higher speed libVLC may lose pictures, so that this has to be
  chosen explicitly. The program then says how many are missing.
- The temporary file is large: a minute of 1080p at 25 fps needs about 4.3 GB. The import ends when
  only 2 GB are left on the disk.
- libVLC 3 does not say which colours a video has. HDR has to be set under **Source**.
- The VLC of Ubuntu and Debian is built without RTSP, so `rtsp://` addresses only work on Windows.
- Discs and transport streams are played for a moment before the import, because libVLC does not know the
  size of their pictures at first and would stretch them.
- On a very busy computer libVLC can lose pictures. The program compares the number with what libVLC has
  decoded, plays the start or end of a file again if something is missing there, and says how many
  frames are missing if that does not help.
- Of transport streams and WMV files, libVLC itself leaves out one of the last two pictures. The program
  cannot notice that. FFmpeg, which is used for these files otherwise, reads all of them.

### HDR

The brightness of SDR white within HDR is 203 nits (ITU-R BT.2408) and can be changed. HDR to SDR
uses the peak brightness from the file, or 1000 nits if there is none, and one of five curves; BT.2390 is
the default. Colours outside of the smaller gamut lose saturation but keep their hue.

On the screen, HDR is always shown with tone mapping, because the window is drawn for an SDR monitor.
Key H shows the signal without it. Dolby Vision and HDR10+ metadata are not used.

## Build

### Linux

Ubuntu 24.04 or later; FFmpeg 6.1 and Qt 6.4 are the minimum versions.

```bash
sudo apt install build-essential cmake ninja-build pkg-config qt6-base-dev \
     libavcodec-dev libavformat-dev libswscale-dev libvlc-dev vlc-plugin-base
cmake --preset release
cmake --build --preset release
build/bin/XvYuvEditor video.mkv
ctest --test-dir build -j 8
```

`cmake --install build --prefix <dir>` installs the program and the libraries with their headers.

### Windows, Visual Studio 2022 or 2026

Open `XvYuvEditor_vs2022.sln` or `XvYuvEditor_vs2026.sln` and build. Neither CMake nor an extension
for Qt is needed. These libraries have to be there:

| Library | Expected in | Property |
|---|---|---|
| Qt 6 for MSVC, x64 | `C:\Qt\6.8.3\msvc2022_64` | `XvQtDir` |
| FFmpeg 6.1 or later, shared, with `bin`, `include` and `lib` | `deps\ffmpeg` | `XvFFmpegDir` |
| libVLC: the unpacked `vlc-3.0.24-win64.7z` of videolan.org (not the `.zip`, which has no SDK) | `deps\vlc-3.0.24` | `XvVlcDir` |

For other places set environment variables with the names of the properties, or write a file
`vs\local.props`, which git ignores:

```xml
<Project>
  <PropertyGroup>
    <XvQtDir>D:\Qt\6.9.0\msvc2022_64</XvQtDir>
  </PropertyGroup>
</Project>
```

The result is in `out\vs2022\Release` or `out\vs2026\Release`, with all DLLs, and runs from there. To
pass it on, leave out the tests and the `.pdb`, `.lib` and `.exp` files; the other PC needs Microsoft's
Visual C++ Redistributable.

The projects are written by `scripts/make_vs_projects.py`. Run it after adding or removing a source file;
the test `vs_projects` notices if that was forgotten.

## The libraries

| | |
|---|---|
| **`XvPixel`** | The formats, reading and writing them, crop, scale, colours, HDR, drawing for a monitor. Needs only the C++ standard library |
| **`XvMedia`** | Opens files with FFmpeg and libVLC, gives frames by number, exports. Uses `XvPixel` |
| **`XvYuvEditor`** | The Qt application |

They are C++20 without Qt and can be used in other programs. Converting an HDR video to 1080p SDR in
NV12, frames 100 to 199:

```cpp
#include <XvMedia/XvExporter.h>

std::string error;
auto video = xv::xvOpenMedia("hdr.mkv", {}, {}, error);
if (!video)
    return fail(error);

xv::XvExportOptions options;
options.path = "sdr_1920x1080_nv12.yuv";
options.first = 100;
options.last = 199;
options.settings.width = 1920;
options.settings.height = 1080;
options.settings.format = xv::xvFindFormat("nv12");
options.settings.color = xv::xvColorSdr709();
xv::XvExportResult result = xv::xvExport(*video, options, {});
```

A new format is one entry in `libs/XvPixel/src/XvFormat.cpp`: it says at which bits of a group of bytes the
samples are, and reading, writing, the list in the window and the tests follow from that.

## Formats

The identifiers are those of FFmpeg where FFmpeg has the format. The list in the program also finds other
names, such as `YUY2`, `I420`, `YV12`, `Y210` or `v308`. `yuvj420p` and `J420` are `yuv420p` with the full range.

| | |
|---|---|
| Planar | `yuv420p` `yuv422p` `yuv444p` with 8, 9, 10, 12, 14, 16 bit; `yuv440p` with 8, 10, 12 bit; `yuv411p` `yuv410p`; V before U (`yvu420p` = YV12, ...); samples in the high bits (`...msble`); without gaps (`...packed`); `imc1` to `imc4` |
| Semi-planar | `nv12` `nv21` `nv16` `nv61` `nv24` `nv42`; `p010` `p012` `p016` `p210` `p212` `p216` `p410` `p412` `p416`; samples in the low bits (`nv12p10le`, `nv20le`); `nv15` `nv20packed` `nv30` (Rockchip), `p030` `p230` (Raspberry Pi); `m420`; `av12` with alpha |
| Tiles | `nv12_...` with 4x4, 8x128, 16x16, 32x32, 64x32, 64x32 in Z order (`nv12_64z32` = NV12T) and 16x32 (MM21); 10 bit: `nv15_4l4` `p010_4l4` `nv12_10be_8l128` `mt2110t` `mt2110r` |
| Packed 4:2:2 | `yuyv422` `uyvy422` `yvyu422` `vyuy422` `y210` `y212` `y216` `v210` `v216` `yyuv422` `cyuv` `uyvy422p10be` `uyvy422p12be` (ST 2110) |
| Packed 4:4:4 | `vyu444` (v308) `uyv444` (IYU2) `yuv444packed` `yuv444packed12le` (Y312) `vuyx` `yuvx` `xv30` `v30x` (v410) `xv36` `xv48` `uyv444p10be` `uyv444p12be` (ST 2110); with alpha `vuya` `ayuv` `uyva` (v408) `yuva444packed` `y410` `y412` `ayuv64` `y416` |
| Packed 4:2:0 | Blocks of 2x2 pixels: `yyyyuv420` with 8, 10, 12 bit (ST 2110), `x0l0` `x0l2` `y0l0` `y0l2` (Arm) |
| Packed 4:1:1 | `uyyvyy411` (IYU1) `y41p` `y211` |
| Luma only | `gray` with 8 to 16 bit; `ya8` `ya16` with alpha; without gaps `gray10packedbe` (Y10B), MIPI RAW10 to RAW14 (`gray10mipi`, ...), `gray10ipu3`, `gray10le32` |
| Others | `yuva420p` `yuva422p` `yuva444p` with 8 to 16 bit; big endian variants |

Not supported: less than 8 bits per sample, floating point, and compressed layouts of graphics memory such as
AFBC and UBWC.

Files with a header, additional bytes between the frames, longer rows or additional rows, as in dumps of
video hardware, can be described in the window for the format.
