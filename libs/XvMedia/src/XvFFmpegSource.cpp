#include "XvFFmpeg.h"
#include "XvFile.h"
#include "XvMedia/XvSource.h"

#include <XvPixel/XvProcessor.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <deque>
#include <functional>
#include <unordered_set>
#include <vector>

namespace xv {

namespace {

using Clock = std::chrono::steady_clock;

// Which frames a file has. Shared by all sources that read the same file.
struct FrameIndex {
    struct Key {
        int64_t frame, pts, dts; // dts as it is in the file
        int64_t packet, position; // number of the packet, and where it is in the file or shortly before; -1 = unknown
        int size;
    };
    bool byTime = true;         // frames are recognized by their time; otherwise by counting from the start
    std::vector<int64_t> pts;   // of every frame, in the order of display
    std::vector<Key> keys;      // where decoding can start
    std::vector<int64_t> times; // of every packet, if those in the file are not used
    bool joined = false;        // the times in the file start again somewhere, so they do not say where a frame is
    bool inOrder = false;       // the times say that no frame is decoded before it is shown
    int64_t packets = 0;        // with a picture
};

struct Entry {
    int64_t pts, dts, fileDts, packet, position;
    int size;
    bool key;
};

// The usual distance of two frames, in units of the time base
int64_t usualStep(std::vector<int64_t> times)
{
    std::ranges::sort(times);
    std::vector<int64_t> steps;
    for (size_t i = 1; i < times.size(); ++i)
        if (times[i] > times[i - 1])
            steps.push_back(times[i] - times[i - 1]);
    if (steps.empty())
        return 1;
    std::ranges::nth_element(steps, steps.begin() + std::ptrdiff_t(steps.size() / 2));
    return steps[steps.size() / 2];
}

// AVI and program streams (VOB) do not have the time of every frame, only when it is decoded. In MPEG-1, 2 and 4 a
// frame that others refer to is shown when the next one of these is decoded, and a B frame at once.
void findTimes(std::vector<Entry> &entries)
{
    std::vector<int64_t> decoded;
    for (const Entry &e : entries)
        decoded.push_back(e.dts);
    const int64_t step = usualStep(decoded);
    int64_t next = 0;
    for (size_t i = entries.size(); i-- > 0;) {
        Entry &e = entries[i];
        if (i + 1 == entries.size() || entries[i + 1].dts < e.dts) // the end, or the time starts again
            next = e.dts + step; // the last one comes after the B frames behind it
        if (e.pts == e.dts)
            continue; // a B frame
        if (e.pts == AV_NOPTS_VALUE)
            e.pts = next;
        next = e.dts;
    }
}

// Finds the places where the time starts again and moves everything behind them, so that each part follows
// the one before. The entries are in the order of the file. False: there is no such place.
bool joinParts(std::vector<Entry> &entries)
{
    std::vector<size_t> starts;
    std::vector<int64_t> times;
    for (const Entry &e : entries)
        times.push_back(e.pts);
    const int64_t step = usualStep(times);
    std::unordered_set<int64_t> used; // times in this part
    for (size_t i = 0; i < entries.size(); ++i) {
        // Small steps back also come from files that are not quite right. They matter if two frames have the same time.
        if (i > 0 && entries[i].dts < entries[i - 1].dts && (entries[i - 1].dts - entries[i].dts > 16 * step || used.contains(entries[i].pts))) {
            starts.push_back(i);
            used.clear();
        }
        used.insert(entries[i].pts);
    }
    if (starts.empty())
        return false;
    starts.push_back(entries.size());
    int64_t last = std::ranges::max_element(entries.begin(), entries.begin() + std::ptrdiff_t(starts[0]), {}, &Entry::pts)->pts;
    for (size_t p = 0; p + 1 < starts.size(); ++p) {
        const auto begin = entries.begin() + std::ptrdiff_t(starts[p]), end = entries.begin() + std::ptrdiff_t(starts[p + 1]);
        const int64_t offset = last + step - std::ranges::min_element(begin, end, {}, &Entry::pts)->pts;
        for (auto e = begin; e != end; ++e) {
            e->pts += offset;
            e->dts += offset;
            last = std::max(last, e->pts);
        }
    }
    return true;
}

bool isUrl(const std::string &s) { return s.find("://") != std::string::npos; }

// Interlaced H.264 can have one packet per field. The parser of FFmpeg knows which ones belong together.
class FieldFinder {
public:
    explicit FieldFinder(const AVCodecParameters &parameters)
    {
        if (parameters.codec_id != AV_CODEC_ID_H264)
            return;
        m_parser = av_parser_init(parameters.codec_id);
        m_context.reset(avcodec_alloc_context3(nullptr));
        if (m_parser && m_context && avcodec_parameters_to_context(m_context.get(), &parameters) >= 0)
            m_parser->flags |= PARSER_FLAG_COMPLETE_FRAMES;
        else
            close();
    }
    ~FieldFinder() { close(); }
    FieldFinder(const FieldFinder &) = delete;
    FieldFinder &operator=(const FieldFinder &) = delete;

    // True: the packet has the second field of a frame
    bool isSecond(const AVPacket &packet)
    {
        if (!m_parser)
            return false;
        uint8_t *data = nullptr;
        int size = 0;
        av_parser_parse2(m_parser, m_context.get(), &data, &size, packet.data, packet.size, packet.pts, packet.dts, packet.pos);
        const AVPictureStructure field = m_parser->picture_structure;
        const bool isField = field == AV_PICTURE_STRUCTURE_TOP_FIELD || field == AV_PICTURE_STRUCTURE_BOTTOM_FIELD;
        const bool second = isField && m_open != AV_PICTURE_STRUCTURE_UNKNOWN && m_open != field;
        m_open = isField && !second ? field : AV_PICTURE_STRUCTURE_UNKNOWN;
        return second;
    }

private:
    void close()
    {
        if (m_parser)
            av_parser_close(m_parser);
        m_parser = nullptr;
    }
    AVCodecParserContext *m_parser = nullptr;
    XvAv<AVCodecContext> m_context;
    AVPictureStructure m_open = AV_PICTURE_STRUCTURE_UNKNOWN; // the field that waits for the other one
};

class FFmpegSource final : public XvSource {
public:
    bool open(const std::string &path, const XvProgressFunction &progress, std::string &error)
    {
        m_progress = progress;
        m_info.path = path;
        m_info.engine = XvEngine::FFmpeg;
        const bool ok = openInput(error) && checkSeekable(error) && scan(error) && openInput(error) && openDecoder(error) && checkStart(error)
            && readInfo(error);
        m_progress = nullptr;
        if (m_canceled)
            error = "Canceled";
        return ok && !m_canceled;
    }

    XvPicture read(int64_t frame, std::string &error) override
    {
        if (frame < 0 || frame >= m_info.frameCount) {
            error = "There is no frame " + std::to_string(frame);
            return {};
        }
        const AVFrame *found = find(frame, error);
        return found ? pictureOf(*found, error) : XvPicture{};
    }

    std::unique_ptr<XvSource> clone(std::string &error) const override
    {
        auto copy = std::make_unique<FFmpegSource>();
        copy->m_info = m_info;
        copy->m_index = m_index;
        copy->m_orientation = m_orientation;
        copy->m_onlyInOrder = m_onlyInOrder;
        if (!copy->openInput(error) || !copy->openDecoder(error))
            return nullptr;
        return copy;
    }

    double timeOf(int64_t frame) const override
    {
        if (!m_info.variableFrameRate || m_index->pts.empty())
            return XvSource::timeOf(frame);
        const auto last = int64_t(m_index->pts.size()) - 1;
        const double at = double(m_index->pts[size_t(std::clamp<int64_t>(frame, 0, last))] - m_index->pts.front()) * m_timeBase;
        return frame > last ? at + double(frame - last) / std::max(m_info.frameRate.value(), 1.0) : at;
    }

    int64_t frameAt(double seconds) const override
    {
        if (!m_info.variableFrameRate || m_index->pts.empty())
            return XvSource::frameAt(seconds);
        const double pts = seconds / m_timeBase + double(m_index->pts.front()) + 1e-6;
        const auto next = std::ranges::upper_bound(m_index->pts, pts, {}, [](int64_t p) { return double(p); });
        return std::max<int64_t>(next - m_index->pts.begin() - 1, 0);
    }

private:
    bool report(const char *text, double part, int64_t frames)
    {
        if (!m_progress || m_canceled)
            return !m_canceled;
        const auto now = Clock::now();
        if (now - m_reported < std::chrono::milliseconds(50))
            return true;
        m_reported = now;
        m_canceled = m_progress({text, part, frames}) == XvContinue::Cancel;
        return !m_canceled;
    }

    bool openInput(std::string &error)
    {
        m_decoder.reset();
        m_input.reset();
        m_frames.clear();
        m_position = -1;
        m_begin = 0;
        m_packet = 0;
        m_drained = false;
        AVFormatContext *context = avformat_alloc_context();
        context->interrupt_callback = {[](void *self) { return int(!static_cast<FFmpegSource *>(self)->report("Opening", -1, 0)); }, this};
        std::string url = m_info.path;
        std::error_code failed;
        if (!isUrl(url) && std::filesystem::exists(toPath(url), failed))
            url = "file:" + url;
        if (const int code = avformat_open_input(&context, url.c_str(), nullptr, nullptr); code < 0) {
            error = xvAvError(code);
            return false;
        }
        m_input.reset(context);
        if (const int code = avformat_find_stream_info(context, nullptr); code < 0) {
            error = xvAvError(code);
            return false;
        }
        m_stream = av_find_best_stream(context, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
        if (m_stream < 0) {
            error = "The file has no video";
            return false;
        }
        for (unsigned i = 0; i < context->nb_streams; ++i)
            context->streams[i]->discard = int(i) == m_stream ? AVDISCARD_DEFAULT : AVDISCARD_ALL;
        m_timeBase = av_q2d(context->streams[m_stream]->time_base);
        return true;
    }

    bool checkSeekable(std::string &error)
    {
        const bool live = isUrl(m_info.path) && (m_input->duration == AV_NOPTS_VALUE || (m_input->pb && !(m_input->pb->seekable & AVIO_SEEKABLE_NORMAL)));
        if (live)
            error = "This is a stream that can only be read from start to end";
        return !live;
    }

    // Reads all packets without decoding them
    bool scan(std::string &error)
    {
        auto index = std::make_shared<FrameIndex>();
        std::vector<Entry> entries;
        const AVStream *stream = m_input->streams[m_stream];
        const XvAv<AVPacket> packet(av_packet_alloc());
        const int64_t size = m_input->pb ? avio_size(m_input->pb) : 0;
        int64_t missing = 0, withoutDts = 0, packets = 0, position = -1;
        FieldFinder fields(*stream->codecpar);
        const AVFieldOrder order = stream->codecpar->field_order;
        const bool interlaced = order != AV_FIELD_PROGRESSIVE && order != AV_FIELD_UNKNOWN;
        const auto *codec = avcodec_descriptor_get(stream->codecpar->codec_id);
        const bool inOrder = stream->codecpar->video_delay == 0 && codec && !(codec->props & AV_CODEC_PROP_REORDER);
        if (stream->disposition & AV_DISPOSITION_ATTACHED_PIC) {
            entries.push_back({0, 0, 0, 0, -1, 0, true});
            ++missing;
        }
        while (entries.empty() || !(stream->disposition & AV_DISPOSITION_ATTACHED_PIC)) {
            const int code = av_read_frame(m_input.get(), packet.get());
            if (code == AVERROR(EAGAIN))
                continue;
            if (code < 0)
                break;
            if (packet->stream_index == m_stream) {
                if (packet->pos >= 0)
                    position = packet->pos;
                const bool cutOff = packet->flags & AV_PKT_FLAG_DISCARD; // by an edit list
                const bool second = (interlaced || packet->pts == AV_NOPTS_VALUE) && fields.isSecond(*packet);
                // VP8 has pictures that are only made for others to refer to
                const bool hidden = stream->codecpar->codec_id == AV_CODEC_ID_VP8 && packet->size > 0 && !(packet->data[0] & 0x10);
                if (!cutOff && !second && !hidden) {
                    int64_t pts = packet->pts;
                    if (pts == AV_NOPTS_VALUE && inOrder)
                        pts = packet->dts;
                    missing += pts == AV_NOPTS_VALUE;
                    withoutDts += packet->dts == AV_NOPTS_VALUE;
                    entries.push_back({pts, packet->dts == AV_NOPTS_VALUE ? pts : packet->dts, packet->dts, packets, position, packet->size,
                                       (packet->flags & AV_PKT_FLAG_KEY) != 0});
                }
                ++packets;
            }
            av_packet_unref(packet.get());
            const double part = size > 0 ? double(avio_tell(m_input->pb)) / double(size) : -1;
            if (!report("Looking for the frames", part, int64_t(entries.size())))
                return false;
        }
        if (entries.empty()) {
            error = "The video has no frames";
            return false;
        }
        const AVCodecID id = stream->codecpar->codec_id;
        const bool simpleOrder = id == AV_CODEC_ID_MPEG1VIDEO || id == AV_CODEC_ID_MPEG2VIDEO || id == AV_CODEC_ID_MPEG4;
        const bool found = missing > 0 && simpleOrder && !withoutDts && !(stream->disposition & AV_DISPOSITION_ATTACHED_PIC);
        if (found)
            findTimes(entries);
        index->byTime = found || missing == 0;
        index->packets = int64_t(entries.size());
        if (index->byTime) {
            index->joined = joinParts(entries);
            if (found || index->joined) {
                index->times.resize(size_t(packets), AV_NOPTS_VALUE);
                for (const Entry &e : entries)
                    index->times[size_t(e.packet)] = e.pts;
            }
            index->inOrder = std::ranges::is_sorted(entries, {}, &Entry::pts);
            std::ranges::stable_sort(entries, {}, &Entry::pts);
            for (const Entry &e : entries) {
                if (!index->pts.empty() && index->pts.back() == e.pts)
                    continue; // the second field of a frame
                if (e.key)
                    index->keys.push_back({int64_t(index->pts.size()), e.pts, e.fileDts == AV_NOPTS_VALUE ? e.dts : e.fileDts, e.packet, e.position, e.size});
                index->pts.push_back(e.pts);
            }
        }
        m_info.frameCount = index->byTime ? int64_t(index->pts.size()) : int64_t(entries.size());
        m_index = std::move(index);
        return true;
    }

    // Compares the times of the first packets with what the decoder makes of them
    bool checkStart(std::string &error)
    {
        if (!find(0, error))
            return false;
        if (m_info.frameCount <= 2)
            return checkAnimation(m_info.frameCount, error);
        if (!m_index->byTime)
            return true;
        auto index = std::make_shared<FrameIndex>(*m_index);
        // Some files, such as H.264 in MXF, have the time of decoding in the place of the time to show the frame.
        // And FFmpeg's decoder of AVS does not give each picture its own time.
        const bool ownTimes = !index->times.empty() && !index->joined;
        if ((index->inOrder && m_decoder->has_b_frames > 0) || m_decoder->codec_id == AV_CODEC_ID_CAVS || ownTimes) {
            const int64_t first = m_position;
            int decoded = 0;
            while (decoded < 16 && !m_backwards && decodeNext(error))
                ++decoded;
            if (m_backwards || (ownTimes && m_position - first != decoded)) {
                index->byTime = false;
                index->times.clear();
                m_info.frameCount = index->packets;
                if (index->packets != int64_t(index->pts.size()))
                    index->pts.clear();
                m_index = std::move(index);
                return rewind(error) && find(0, error);
            }
            error.clear();
        }
        // A recording that begins in the middle of a video: the first frames cannot be decoded
        const int64_t skip = m_frames.front().number;
        if (skip <= 0)
            return true;
        index->pts.erase(index->pts.begin(), index->pts.begin() + skip);
        for (FrameIndex::Key &key : index->keys)
            key.frame = std::max<int64_t>(key.frame - skip, 0);
        while (index->keys.size() > 1 && index->keys[1].frame == 0)
            index->keys.erase(index->keys.begin());
        for (Decoded &d : m_frames)
            d.number -= skip;
        m_position -= skip;
        m_info.frameCount = int64_t(index->pts.size());
        m_index = std::move(index);
        return true;
    }

    // One packet can contain a whole animation. All pictures are decoded to see how many there are.
    bool checkAnimation(int64_t packets, std::string &error)
    {
        auto index = std::make_shared<FrameIndex>();
        index->byTime = false;
        const auto timeOf = [](const AVFrame &f) { return f.pts != AV_NOPTS_VALUE ? f.pts : f.best_effort_timestamp; };
        index->pts.push_back(timeOf(*m_frames.front().frame));
        const XvAv<AVFrame> frame(av_frame_alloc());
        while (index->pts.size() < 100000 && nextFrame(*frame, error)) {
            index->pts.push_back(timeOf(*frame));
            if (!report("Looking for the frames", -1, int64_t(index->pts.size())))
                return false;
        }
        error.clear();
        if (packets == 1 && index->pts.size() == 1)
            return true; // a still picture
        if (int64_t(index->pts.size()) > packets) {
            m_info.frameCount = int64_t(index->pts.size());
            if (std::ranges::adjacent_find(index->pts, std::greater_equal<>()) != index->pts.end())
                index->pts.clear(); // no useful times
            m_index = std::move(index);
        }
        return rewind(error) && find(0, error);
    }

    bool openDecoder(std::string &error)
    {
        const AVCodecParameters *parameters = m_input->streams[m_stream]->codecpar;
        const AVCodec *codec = avcodec_find_decoder(parameters->codec_id);
        if (!codec) {
            error = std::string("There is no decoder for ") + avcodec_get_name(parameters->codec_id);
            return false;
        }
        m_decoder.reset(avcodec_alloc_context3(codec));
        avcodec_parameters_to_context(m_decoder.get(), parameters);
        m_decoder->pkt_timebase = m_input->streams[m_stream]->time_base;
        m_decoder->thread_count = 0;
        if (const int code = avcodec_open2(m_decoder.get(), codec, nullptr); code < 0) {
            error = xvAvError(code);
            return false;
        }
        return true;
    }

    bool readInfo(std::string &error)
    {
        const AVStream *stream = m_input->streams[m_stream];
        m_info.container = m_input->iformat->name;
        m_info.codec = avcodec_get_name(stream->codecpar->codec_id);
        AVRational rate = av_guess_frame_rate(m_input.get(), m_input->streams[m_stream], nullptr);
        const std::vector<int64_t> &pts = m_index->pts;
        // The times of a file without a container are made up, but the video itself often knows its rate
        const bool noTimes = (m_input->iformat->flags & AVFMT_NOTIMESTAMPS) && rate.num > 0;
        if (noTimes && m_decoder->framerate.num > 0 && m_decoder->framerate.den > 0)
            rate = m_decoder->framerate;
        if (pts.size() > 2 && !noTimes) {
            // The same distance everywhere, apart from rounding to the time base?
            const double span = double(pts.back() - pts.front());
            double step = span / double(pts.size() - 1);
            const double tolerance = std::max(std::min(1.5, step * 0.6), step * 0.4); // the time base can be as long as a frame
            for (size_t i = 1; i < pts.size() && !m_info.variableFrameRate; ++i)
                m_info.variableFrameRate = std::fabs(double(pts[i] - pts[0]) - step * double(i)) > tolerance;
            if (m_info.variableFrameRate) { // a pause in the recording does not make the video slower
                const double pause = std::max(8 * double(usualStep(pts)), 1 / m_timeBase);
                double sum = 0, count = 0;
                for (size_t i = 1; i < pts.size(); ++i)
                    if (const auto distance = double(pts[i] - pts[i - 1]); distance <= pause)
                        sum += distance, ++count;
                step = sum / count;
            }
            const double measured = 1 / (step * m_timeBase);
            if (m_info.variableFrameRate || rate.num <= 0 || std::fabs(av_q2d(rate) - measured) > measured * 0.02) {
                const XvRational r = xvFrameRate(measured);
                rate = {r.num, r.den};
            }
        }
        m_info.frameRate = rate.num > 0 && rate.den > 0 ? XvRational{rate.num, rate.den} : XvRational{25, 1};
        if (const XvRational usual = xvFrameRate(m_info.frameRate.value()); usual.den != 1000) // 2997/100 is 30000/1001
            m_info.frameRate = usual;

        const AVFrame *first = find(0, error);
        if (!first)
            return false;
        const AVPacketSideData *side = av_packet_side_data_get(stream->codecpar->coded_side_data, stream->codecpar->nb_coded_side_data,
                                                               AV_PKT_DATA_DISPLAYMATRIX);
        const AVFrameSideData *frameSide = av_frame_get_side_data(first, AV_FRAME_DATA_DISPLAYMATRIX);
        if (side || frameSide)
            m_orientation = xvOrientationOf(reinterpret_cast<const int32_t *>(side ? side->data : frameSide->data));
        const XvPicture picture = pictureOf(*first, error);
        if (!picture.isValid())
            return false;
        const char *stored = av_get_pix_fmt_name(AVPixelFormat(first->format));
        m_info.storedAs = stored ? stored : "";
        m_info.width = picture.width();
        m_info.height = picture.height();
        m_info.format = xvPlanarFormat(picture.log2ChromaW(), picture.log2ChromaH(), picture.hasChroma(), picture.hasAlpha(), picture.depth());
        m_info.color = picture.color;
        if (m_info.container.rfind("yuv4mpeg", 0) == 0) // has no place for HDR or a matrix, but the name may say it
            m_info.color = xvOverrideColor(xvGuessRaw(m_info.path).options.color, m_info.color);
        AVRational aspect = av_guess_sample_aspect_ratio(m_input.get(), m_input->streams[m_stream], nullptr);
        if (aspect.num > 0 && aspect.den > 0)
            m_info.pixelAspect = m_orientation.turns & 1 ? XvRational{aspect.den, aspect.num} : XvRational{aspect.num, aspect.den};
        if (!m_index->byTime && m_info.frameCount > 1)
            m_info.note = "The file has no timestamps. Going backwards means decoding from the start and takes longer.";
        // Pictures one after the other in a file: the place of each is not exactly known
        const std::string container = m_info.container;
        m_onlyInOrder |= container.size() > 5 && container.ends_with("_pipe") && stream->codecpar->codec_id != AV_CODEC_ID_MJPEG;
        return true;
    }

    // Pictures always have the size and format of the first one, even if the video changes them
    XvPicture pictureOf(const AVFrame &frame, std::string &error)
    {
        XvPicture picture = xvOriented(m_converter.convert(frame, error), m_orientation);
        if (!picture.isValid() || !m_info.format)
            return picture;
        picture.color = m_info.color;
        if (picture.width() != m_info.width || picture.height() != m_info.height || picture.depth() != m_info.format->depth
            || picture.log2ChromaW() != m_info.format->log2ChromaW || picture.log2ChromaH() != m_info.format->log2ChromaH
            || picture.hasChroma() != m_info.format->hasChroma() || picture.hasAlpha() != m_info.format->hasAlpha()) {
            XvProcessSettings same;
            same.width = m_info.width;
            same.height = m_info.height;
            same.format = m_info.format;
            return XvProcessor(same).process(picture);
        }
        return picture;
    }

    // ----- Decoding ------------------------------------------------------------------------

    struct Decoded {
        int64_t number;
        XvAv<AVFrame> frame;
    };

    int64_t numberOf(const AVFrame &frame) const
    {
        if (!m_index->byTime)
            return m_position + 1;
        const int64_t pts = frame.pts != AV_NOPTS_VALUE ? frame.pts : frame.best_effort_timestamp;
        const std::vector<int64_t> &all = m_index->pts;
        if (pts == AV_NOPTS_VALUE)
            return m_position + 1;
        const auto at = std::ranges::lower_bound(all, pts);
        if (at == all.end())
            return int64_t(all.size()) - 1;
        if (*at == pts || at == all.begin())
            return at - all.begin();
        return (pts - *(at - 1) < *at - pts ? at - 1 : at) - all.begin();
    }

    // The next frame in the order of display; nullptr at the end
    const Decoded *decodeNext(std::string &error)
    {
        XvAv<AVFrame> frame(av_frame_alloc());
        while (nextFrame(*frame, error)) {
            const int64_t number = numberOf(*frame);
            if (number <= m_position && m_position >= 0) {
                m_backwards |= number < m_position;
                continue; // the same time twice
            }
            m_position = number;
            if (saysNothing(*frame))
                av_frame_make_writable(frame.get()); // a copy, if the decoder still has it
            size_t bytes = 0;
            for (const AVBufferRef *b : frame->buf)
                bytes += b ? size_t(b->size) : 0;
            const size_t keep = std::clamp<size_t>((size_t(512) << 20) / std::max<size_t>(bytes, 1), 4, 64);
            while (m_frames.size() >= keep)
                m_frames.pop_front();
            m_frames.push_back({number, std::move(frame)});
            return &m_frames.back();
        }
        return nullptr;
    }

    // What the decoder returns next; false at the end
    bool nextFrame(AVFrame &frame, std::string &error)
    {
        const XvAv<AVPacket> packet(av_packet_alloc());
        for (;;) {
            const int got = avcodec_receive_frame(m_decoder.get(), &frame);
            if (got == 0)
                return true;
            if (got == AVERROR_EOF)
                return false;
            if (got != AVERROR(EAGAIN)) {
                error = xvAvError(got);
                if (m_drained)
                    return false;
                // A damaged picture: go on with the next packet
            }
            if (m_drained)
                return false;
            const int code = av_read_frame(m_input.get(), packet.get());
            if (code == AVERROR(EAGAIN))
                continue;
            if (code < 0) {
                avcodec_send_packet(m_decoder.get(), nullptr);
                m_drained = true;
                continue;
            }
            if (packet->stream_index == m_stream)
                decode(*packet);
            av_packet_unref(packet.get());
        }
    }

    void decode(AVPacket &packet)
    {
        if (!m_index->times.empty()) {
            packet.pts = m_packet < int64_t(m_index->times.size()) ? m_index->times[size_t(m_packet)] : AV_NOPTS_VALUE;
            packet.dts = AV_NOPTS_VALUE;
            ++m_packet;
        }
        avcodec_send_packet(m_decoder.get(), &packet);
    }

    bool seekTo(const FrameIndex::Key &key, bool byDts)
    {
        if (!m_index->times.empty())
            return (!m_index->joined && seekToPacket(key, false)) || seekToPacket(key, true);
        const int64_t target = byDts ? key.dts : key.pts;
        if (avformat_seek_file(m_input.get(), m_stream, INT64_MIN, target, target, 0) < 0)
            return false;
        startAt(key);
        return true;
    }

    // Like seekTo(), but the packet at which it arrives has to be known to give it its time
    bool seekToPacket(const FrameIndex::Key &key, bool byPosition)
    {
        if (byPosition && (key.position < 0 || (m_input->iformat->flags & AVFMT_NO_BYTE_SEEK)))
            return false;
        const int64_t target = byPosition ? key.position : key.dts;
        if (avformat_seek_file(m_input.get(), m_stream, INT64_MIN, target, target, byPosition ? AVSEEK_FLAG_BYTE : 0) < 0)
            return false;
        const XvAv<AVPacket> packet(av_packet_alloc());
        for (int i = 0; i < 1000 && av_read_frame(m_input.get(), packet.get()) >= 0; ++i) {
            if (packet->stream_index == m_stream && (packet->flags & AV_PKT_FLAG_KEY)) {
                // There can be the rest of a packet first, or an earlier key frame
                const auto at = std::ranges::find_if(m_index->keys, [&](const FrameIndex::Key &k) {
                    return k.size == packet->size && (byPosition ? k.packet == key.packet : k.dts == packet->dts && k.frame <= key.frame);
                });
                if (at != m_index->keys.end()) {
                    startAt(*at);
                    m_packet = at->packet;
                    decode(*packet);
                    return true;
                }
            }
            av_packet_unref(packet.get());
        }
        return false;
    }

    void startAt(const FrameIndex::Key &key)
    {
        m_begin = key.frame;
        avcodec_flush_buffers(m_decoder.get());
        m_frames.clear();
        m_position = -1;
        m_drained = false;
    }

    bool rewind(std::string &error) { return openInput(error) && openDecoder(error); }

    // Many old formats store only what changes, but their files call every packet a key frame. A decoder that has
    // jumped there shows an incomplete picture. This looks at the first frame after a jump.
    bool isComplete(const AVFrame &frame) const
    {
        switch (m_decoder->codec_id) {
        case AV_CODEC_ID_H264: // wait for a complete picture themselves
        case AV_CODEC_ID_HEVC:
        case AV_CODEC_ID_VVC:
        case AV_CODEC_ID_AV1:
        case AV_CODEC_ID_VP8:
        case AV_CODEC_ID_VP9: return true;
        default: break;
        }
        // B: is shown before its I frame
        return !saysNothing(frame) && (isIntraOnly() || frame.pict_type == AV_PICTURE_TYPE_I || frame.pict_type == AV_PICTURE_TYPE_B);
    }

    bool isIntraOnly() const
    {
        const AVCodecDescriptor *codec = avcodec_descriptor_get(m_decoder->codec_id);
        return codec && (codec->props & AV_CODEC_PROP_INTRA_ONLY);
    }

    // Decoders that do not tell complete pictures from changes. Some of them go on drawing into the same picture.
    bool saysNothing(const AVFrame &frame) const
    {
        switch (m_decoder->codec_id) {
        case AV_CODEC_ID_8BPS: // these say that every picture is complete
        case AV_CODEC_ID_ANSI:
        case AV_CODEC_ID_CSCD:
        case AV_CODEC_ID_JV:
        case AV_CODEC_ID_TDSC:
        case AV_CODEC_ID_TMV:
        case AV_CODEC_ID_VMNC: return true;
        default: return frame.pict_type == AV_PICTURE_TYPE_NONE && !isIntraOnly();
        }
    }

    // back: with how many key frames before the frame it begins, if it has to jump
    const AVFrame *find(int64_t frame, std::string &error, int back = 1)
    {
        // If there is no such frame, because it is damaged or its packet is empty, the one before stays on the screen
        const auto after = std::ranges::upper_bound(m_frames, frame, {}, &Decoded::number);
        if (back == 1 && after != m_frames.begin() && (after != m_frames.end() || std::prev(after)->number == frame))
            return std::prev(after)->frame.get();

        // The last key frame that is not behind the wanted frame
        const auto &keys = m_index->keys;
        auto key = std::ranges::upper_bound(keys, frame, {}, &FrameIndex::Key::frame);
        const bool behind = frame <= m_position; // it has to be decoded again
        const bool jump = m_position >= 0 && key != keys.begin() && std::prev(key)->frame > m_position + 1;
        const Decoded *d = nullptr;
        if (m_onlyInOrder) {
            if (behind && !rewind(error))
                return nullptr;
        } else if (behind || jump || back > 1 || (m_position < 0 && frame > 0 && key != keys.begin() && std::prev(key)->frame > 0)) {
            // Containers differ in what they compare the time with, and may arrive too late. Then
            // it is tried again from further ahead.
            while (!d && key - keys.begin() >= back && m_index->byTime) {
                const FrameIndex::Key &k = *(key - back);
                if (k.frame == 0 && back > 1)
                    break;
                if (!seekTo(k, m_seekByDts))
                    break;
                d = decodeNext(error);
                if (d && k.frame > 0 && !isComplete(*d->frame)) {
                    m_onlyInOrder = true;
                    d = nullptr;
                    break;
                }
                if (d && d->number > frame) {
                    d = nullptr;
                    if (!m_seekByDts)
                        m_seekByDts = true;
                    else
                        back *= 2;
                } else if (!d) {
                    break;
                }
            }
            if (!d && !rewind(error))
                return nullptr;
        }
        // The decoder can lose frames directly after a jump. Then it gets a longer run-up.
        const bool justJumped = back == 1 && m_begin > 0 && key != keys.begin() && std::prev(key)->frame == m_begin;
        while (!d || d->number < frame) {
            d = decodeNext(error);
            if (!d && justJumped)
                return find(frame, error, 2);
            if (!d) {
                if (m_position >= 0) // now the real number is known; packets at the end may be damaged
                    m_info.frameCount = std::min(m_info.frameCount, m_position + 1);
                if (error.empty())
                    error = "Frame " + std::to_string(frame) + " cannot be decoded";
                return nullptr;
            }
        }
        error.clear();
        if (d->number > frame && justJumped)
            return find(frame, error, 2);
        if (d->number > frame && m_frames.size() > 1) // `d` is the last one
            return m_frames[m_frames.size() - 2].frame.get();
        return d->frame.get();
    }

    XvProgressFunction m_progress;
    Clock::time_point m_reported{};
    bool m_canceled = false;

    XvAv<AVFormatContext> m_input;
    XvAv<AVCodecContext> m_decoder;
    int m_stream = -1;
    double m_timeBase = 1;
    std::shared_ptr<const FrameIndex> m_index;
    bool m_seekByDts = false;
    bool m_onlyInOrder = false; // no jumps, because the key frames are none
    XvOrientation m_orientation;

    std::deque<Decoded> m_frames; // the last ones, for stepping back
    int64_t m_position = -1;      // number of the last decoded frame
    bool m_drained = false;
    bool m_backwards = false;     // a frame came whose time is before that of the last one
    int64_t m_begin = 0;          // the key frame at which decoding began, 0 = at the start of the file
    int64_t m_packet = 0;         // number of the next packet, only right if FrameIndex::times is used
    XvFrameConverter m_converter;
};

} // namespace

std::unique_ptr<XvSource> xvOpenFFmpeg(const std::string &path, const XvProgressFunction &progress, std::string &error)
{
    [[maybe_unused]] static const int quiet = [] {
        av_log_set_level(AV_LOG_FATAL);
        return 0;
    }();
    auto source = std::make_unique<FFmpegSource>();
    if (!source->open(path, progress, error))
        return nullptr;
    error.clear();
    return source;
}

} // namespace xv
