#pragma once

#include "XvMediaExport.h"

#include <XvPixel/XvColor.h>
#include <XvPixel/XvFormat.h>
#include <XvPixel/XvPicture.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace xv {

struct XvRational {
    int num = 25, den = 1;
    double value() const { return den ? double(num) / den : 0; }
    bool operator==(const XvRational &) const = default;
};
// 23.976 -> 24000/1001
XVMEDIA_API XvRational xvFrameRate(double fps);

enum class XvEngine { Raw, FFmpeg, LibVlc };

// All paths and texts are UTF-8.
struct XvSourceInfo {
    std::string path;
    XvEngine engine = XvEngine::Raw;
    std::string container;   // "matroska"
    std::string codec;       // "hevc"
    std::string storedAs;    // format of the decoder or the file: "yuv420p10le", "bgra"
    const XvFormat *format = nullptr; // the YUV format that read() returns; planar for media files
    int width = 0, height = 0;
    XvRational frameRate;
    bool variableFrameRate = false;
    int64_t frameCount = 0;
    XvColorInfo color;       // as far as known
    XvRational pixelAspect{1, 1};
    std::string note;        // something that the user should know, or empty
};

// Pictures of a video by number. Not thread-safe; use clone() for another thread.
class XVMEDIA_API XvSource {
public:
    virtual ~XvSource() = default;
    const XvSourceInfo &info() const { return m_info; }
    // Frame 0..frameCount-1. An invalid picture and a text in `error` if that is not possible.
    virtual XvPicture read(int64_t frame, std::string &error) = 0;
    // The same video, opened again. nullptr and a text in `error` if that fails.
    virtual std::unique_ptr<XvSource> clone(std::string &error) const = 0;
    // When a frame is shown, in seconds from the first one
    virtual double timeOf(int64_t frame) const;
    // The frame that is shown at this time
    virtual int64_t frameAt(double seconds) const;

protected:
    XvSourceInfo m_info;
};

// ----- Files that only contain samples ------------------------------------------------------

struct XvRawOptions {
    const XvFormat *format = nullptr;
    int width = 0, height = 0;
    XvRational frameRate;
    int64_t offset = 0; // bytes before the first frame
    int64_t gap = 0;    // bytes between two frames
    XvRowOptions rows;
    XvColorInfo color;
};

XVMEDIA_API std::unique_ptr<XvSource> xvOpenRaw(const std::string &path, const XvRawOptions &options, std::string &error);

struct XvRawGuess {
    XvRawOptions options;
    bool sizeKnown = false;   // the name says how large the picture is
    bool formatKnown = false; // the name says the format
};
// "crew_704x576_30fps_yuv420p10le.yuv", "akiyo_qcif.yuv", "park_1080p50_nv12.raw"
XVMEDIA_API XvRawGuess xvGuessRaw(const std::string &path);
// The part of a name that xvGuessRaw() understands: "704x576_30fps_yuv420p10le"
XVMEDIA_API std::string xvRawNameFor(int width, int height, XvRational frameRate, const XvFormat &format, const XvColorInfo &color);
// Files with one of the usual extensions: .yuv, .raw, .nv12, .v210, ...
XVMEDIA_API bool xvLooksRaw(const std::string &path);

// ----- Media files --------------------------------------------------------------------------

struct XvProgress {
    std::string text; // what is being done
    double part = -1; // 0..1; negative = unknown
    int64_t frames = 0;
};
enum class XvContinue {
    Yes,
    Stop,  // finish with what has been read until now
    Cancel // give up
};
using XvProgressFunction = std::function<XvContinue(const XvProgress &)>;

// Opens a file with FFmpeg. Every frame can be read exactly, because all packets of the file
// are looked at first. That takes a moment with large files.
XVMEDIA_API std::unique_ptr<XvSource> xvOpenFFmpeg(const std::string &path, const XvProgressFunction &progress, std::string &error);

struct XvVlcOptions {
    double start = 0;    // seconds; libVLC may begin some frames earlier
    double duration = 0; // seconds, 0 = until the end
    std::string cacheDirectory;            // for the decoded pictures, empty = that for temporary files
    uint64_t keepFree = 2ull << 30;        // bytes that stay free on the disk
    double openTimeout = 20;               // seconds until the first picture has to be there
    double speed = 1; // times real time. libVLC silently loses pictures when it is changed: only for a quick look
    std::string extraOptions;              // options for libVLC, separated by spaces: ":network-caching=1000"
};
// Plays a file, disc, stream or device with libVLC once and stores all pictures in a temporary
// file, because libVLC cannot go to an exact frame. That takes as long as the video. The
// temporary file is deleted with the source.
XVMEDIA_API std::unique_ptr<XvSource> xvOpenVlc(const std::string &location, const XvVlcOptions &options, const XvProgressFunction &progress,
                                                std::string &error);

// FFmpeg, and libVLC for what FFmpeg cannot open
XVMEDIA_API std::unique_ptr<XvSource> xvOpenMedia(const std::string &location, const XvVlcOptions &options, const XvProgressFunction &progress,
                                                  std::string &error);

// "FFmpeg 6.1.1, libVLC 3.0.20"
XVMEDIA_API std::string xvMediaVersions();

} // namespace xv
