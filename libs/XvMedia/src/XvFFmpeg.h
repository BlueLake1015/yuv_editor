#pragma once

#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/display.h>
#include <libavutil/imgutils.h>
#include <libavutil/mastering_display_metadata.h>
#include <libavutil/pixdesc.h>
#include <libswscale/swscale.h>
}
#ifdef _MSC_VER
#pragma warning(pop)
#endif

#include <XvPixel/XvPicture.h>

#include <memory>
#include <string>

namespace xv {

struct XvAvDelete {
    void operator()(AVFormatContext *p) const { avformat_close_input(&p); }
    void operator()(AVCodecContext *p) const { avcodec_free_context(&p); }
    void operator()(AVFrame *p) const { av_frame_free(&p); }
    void operator()(AVPacket *p) const { av_packet_free(&p); }
    void operator()(SwsContext *p) const { sws_freeContext(p); }
};
template <class T>
using XvAv = std::unique_ptr<T, XvAvDelete>;

std::string xvAvError(int code);

// Makes pictures of decoded frames, whatever their pixel format is.
class XvFrameConverter {
public:
    // RGB becomes 4:4:4 with two more bits, which is enough to get the same RGB back
    XvPicture convert(const AVFrame &frame, std::string &error);

private:
    XvAv<SwsContext> m_sws;
    int m_width = 0, m_height = 0, m_format = -1;
};

XvColorInfo xvColorOf(const AVFrame &frame);
// By 0 to 3 quarter turns clockwise
XvPicture xvRotated(const XvPicture &picture, int quarterTurns);

// How a file wants its pictures to be shown: first mirrored (left and right exchanged), then turned
struct XvOrientation {
    bool mirrored = false;
    int turns = 0; // quarter turns clockwise
};
XvOrientation xvOrientationOf(const int32_t *displayMatrix);
XvPicture xvOriented(const XvPicture &picture, XvOrientation orientation);

} // namespace xv
