#include "XvFFmpeg.h"
#include "XvFile.h"
#include "XvMedia/XvSource.h"

#include <XvPixel/XvFormat.h>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#ifdef _MSC_VER // the headers of libVLC expect it
#include <BaseTsd.h>
typedef SSIZE_T ssize_t;
#endif
#else
#include <csignal>
#include <unistd.h>
#endif
#include <vlc/vlc.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <sstream>
#include <thread>
#include <vector>

namespace xv {

namespace {

using Clock = std::chrono::steady_clock;
constexpr const char *CachePrefix = "XvYuvEditor-";

long processId()
{
#ifdef _WIN32
    return long(GetCurrentProcessId());
#else
    return long(getpid());
#endif
}

bool isRunning(long pid)
{
#ifdef _WIN32
    const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, DWORD(pid));
    DWORD code = 0;
    const bool running = process && GetExitCodeProcess(process, &code) && code == STILL_ACTIVE;
    if (process)
        CloseHandle(process);
    return running;
#else
    return kill(pid_t(pid), 0) == 0 || errno == EPERM;
#endif
}

// The decoded pictures. The file is deleted with the last source that uses it.
struct CacheFile {
    std::filesystem::path path;
    ~CacheFile()
    {
        std::error_code ignored;
        std::filesystem::remove(path, ignored);
    }
};

// Files of this program that were left behind by a crash can be many gigabytes large
void removeOldFiles(const std::filesystem::path &directory)
{
    std::error_code ignored;
    for (const auto &entry : std::filesystem::directory_iterator(directory, ignored)) {
        const std::string name = fromPath(entry.path().filename());
        if (name.rfind(CachePrefix, 0) != 0 || entry.path().extension() != ".cache")
            continue;
        const long pid = std::atol(name.c_str() + std::strlen(CachePrefix));
        if (pid > 0 && !isRunning(pid))
            std::filesystem::remove(entry.path(), ignored);
    }
}

struct Chroma {
    const char *vlc;     // as libVLC names it
    const char *request; // what is asked for instead, usually the same
    const char *format;  // as XvPixel names it
    bool fullRange = false;
};
constexpr Chroma Chromas[] = {
    {"I420", "I420", "yuv420p"},     {"IYUV", "I420", "yuv420p"},     {"YV12", "I420", "yuv420p"},     {"J420", "J420", "yuv420p", true},
    {"I422", "I422", "yuv422p"},     {"J422", "J422", "yuv422p", true}, {"I444", "I444", "yuv444p"},   {"J444", "J444", "yuv444p", true},
    {"I440", "I440", "yuv440p"},     {"J440", "J440", "yuv440p", true}, {"I411", "I411", "yuv411p"},   {"I410", "I410", "yuv410p"},
    {"GREY", "GREY", "gray"},        {"NV12", "NV12", "nv12"},        {"NV21", "NV21", "nv21"},        {"NV16", "NV16", "nv16"},
    {"NV61", "NV61", "nv61"},        {"NV24", "NV24", "nv24"},        {"P010", "P010", "p010le"},      {"YUY2", "YUY2", "yuyv422"},
    {"UYVY", "UYVY", "uyvy422"},     {"YVYU", "YVYU", "yvyu422"},     {"VYUY", "VYUY", "vyuy422"},     {"I09L", "I09L", "yuv420p9le"},
    {"I0AL", "I0AL", "yuv420p10le"}, {"I0CL", "I0CL", "yuv420p12le"}, {"I0FL", "I0FL", "yuv420p16le"}, {"I29L", "I29L", "yuv422p9le"},
    {"I2AL", "I2AL", "yuv422p10le"}, {"I2CL", "I2CL", "yuv422p12le"}, {"I49L", "I49L", "yuv444p9le"},  {"I4AL", "I4AL", "yuv444p10le"},
    {"I4CL", "I4CL", "yuv444p12le"}, {"I4FL", "I4FL", "yuv444p16le"}};
constexpr const char *RgbChromas[] = {"RV32", "RV24", "RV16", "RV15", "RGB2", "RGBA", "BGRA", "ARGB", "RGBP", "GBRP", "G0AL", "G09L", "XY12"};

class Recorder {
public:
    enum class Part {
        All,   // is written to a file
        Start, // only the first pictures, for head()
        End    // everything from the start time on, for tail()
    };
    Recorder(const XvVlcOptions &options, const XvProgressFunction &progress, Part part) : m_options(options), m_progress(progress), m_part(part) {}
    ~Recorder()
    {
        close();
        if (m_vlc)
            libvlc_release(m_vlc);
    }

    bool run(const std::string &location, const std::filesystem::path &file, std::string &error)
    {
        m_path = file;
        if (m_part == Part::All)
            m_out.open(file, std::ios::binary | std::ios::trunc);
        if (m_part == Part::All && !m_out) {
            error = "The temporary file " + fromPath(file) + " cannot be written";
            return false;
        }
        std::vector<std::string> arguments = {"--no-audio",       "--no-spu",     "--no-osd",           "--no-video-title-show",
                                              "--no-drop-late-frames", "--no-skip-frames", "--deinterlace=0", "--quiet",
                                              // With several threads libVLC does not wait for the last pictures
                                              "--avcodec-threads=1", "--avcodec-hw=none",
                                              // When reading is late, libVLC throws away what it has: read far ahead
                                              "--file-caching=5000", "--disc-caching=5000", "--clock-jitter=60000"};
        std::istringstream extra(m_options.extraOptions);
        for (std::string option; extra >> option;)
            (option.rfind("--", 0) == 0 ? arguments : m_mediaOptions).push_back(option);
        std::vector<const char *> argv;
        for (const std::string &a : arguments)
            argv.push_back(a.c_str());
        m_vlc = libvlc_new(int(argv.size()), argv.data());
        if (!m_vlc) {
            error = "libVLC cannot be started. Are its plugins there, and are the options right?";
            return false;
        }

        std::error_code failed;
        const bool local = location.find("://") == std::string::npos;
        libvlc_media_t *media = local
            ? libvlc_media_new_path(m_vlc, fromPath(std::filesystem::absolute(toPath(location), failed).make_preferred()).c_str())
            : libvlc_media_new_location(m_vlc, location.c_str());
        // A playlist or folder has the videos as sub-items; the first one is taken
        for (int depth = 0; media && depth < 4; ++depth) {
            play(media);
            if (m_frames > 0 || m_canceled || m_stopped || m_diskFull)
                break;
            libvlc_media_list_t *items = libvlc_media_subitems(media);
            libvlc_media_t *next = nullptr;
            if (items) {
                libvlc_media_list_lock(items);
                if (libvlc_media_list_count(items) > 0)
                    next = libvlc_media_list_item_at_index(items, 0);
                libvlc_media_list_unlock(items);
                libvlc_media_list_release(items);
            }
            if (!next)
                break;
            close();
            media = next;
        }
        close();
        m_out.close();
        if (m_canceled)
            error = "Canceled";
        else if (m_diskFull && !m_frames)
            error = "There is not enough space on the disk for the decoded pictures";
        else if (!m_frames)
            error = m_timedOut ? "There was no picture within " + std::to_string(int(m_options.openTimeout)) + " seconds"
                               : "There is no video that libVLC can play";
        return error.empty();
    }

    const XvFormat *format() const { return m_format; }
    int width() const { return m_width; }
    int height() const { return m_height; }
    int64_t frames() const { return m_frames; }
    bool fullRange() const { return m_fullRange; }
    bool diskFull() const { return m_diskFull; }
    XvRational rate() const { return m_rate; }
    const std::string &codec() const { return m_codec; }
    // The first pictures as they are in the file. Before them, the file has space for one more.
    const std::vector<std::vector<uint8_t>> &head() const { return m_head; }
    const std::deque<std::vector<uint8_t>> &tail() const { return m_tail; } // the last ones
    bool playedToEnd() const { return m_ended && !m_canceled && !m_stopped && !m_enough && !m_diskFull; }
    static constexpr size_t EdgeSize = 6;

private:
    // Takes over the media
    void play(libvlc_media_t *media)
    {
        m_media = media;
        if (m_options.start > 0)
            libvlc_media_add_option(media, (":start-time=" + std::to_string(m_options.start)).c_str());
        for (const std::string &o : m_mediaOptions)
            libvlc_media_add_option(media, o.c_str());
        m_player = libvlc_media_player_new_from_media(media);
        libvlc_video_set_callbacks(m_player, onLock, nullptr, onDisplay, this);
        libvlc_video_set_format_callbacks(m_player, onFormat, nullptr);
        libvlc_event_manager_t *events = libvlc_media_player_event_manager(m_player);
        m_ended = false;
        for (const libvlc_event_e type : {libvlc_MediaPlayerEndReached, libvlc_MediaPlayerEncounteredError})
            libvlc_event_attach(events, type, [](const libvlc_event_t *, void *self) { static_cast<Recorder *>(self)->m_ended = true; }, this);
        if (m_options.speed > 0 && m_options.speed != 1)
            libvlc_media_player_set_rate(m_player, float(m_options.speed));
        libvlc_media_player_play(m_player);

        const auto begin = Clock::now();
        while (!m_ended && !m_diskFull) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            const int64_t frames = m_frames;
            if (!frames && std::chrono::duration<double>(Clock::now() - begin).count() > m_options.openTimeout) {
                m_timedOut = true;
                break;
            }
            if (m_enough)
                break;
            if (m_progress) {
                const float position = libvlc_media_player_get_position(m_player);
                const libvlc_time_t length = libvlc_media_player_get_length(m_player);
                double part = length > 0 && position >= 0 ? double(position) : -1;
                if (part >= 0 && m_options.duration > 0)
                    part = std::clamp((part * double(length) / 1000 - m_options.start) / m_options.duration, 0.0, 1.0);
                const XvContinue answer = m_progress({frames ? "Importing with libVLC" : "Opening with libVLC", frames ? part : -1, frames});
                m_canceled = answer == XvContinue::Cancel;
                m_stopped = answer == XvContinue::Stop;
                if (m_canceled || m_stopped)
                    break;
            }
        }
        m_finished = !m_ended; // after the end, nothing is missing; otherwise the rest is not wanted
        libvlc_media_player_stop(m_player);
        m_finished = false;
    }

    void close()
    {
        if (m_player)
            libvlc_media_player_release(m_player);
        if (m_media)
            libvlc_media_release(m_media);
        m_player = nullptr;
        m_media = nullptr;
    }

    // ----- Called by libVLC's threads --------------------------------------------------------

    static unsigned onFormat(void **opaque, char *chroma, unsigned *width, unsigned *height, unsigned *pitches, unsigned *lines)
    {
        return static_cast<Recorder *>(*opaque)->setFormat(chroma, width, height, pitches, lines);
    }

    unsigned setFormat(char *chroma, unsigned *width, unsigned *height, unsigned *pitches, unsigned *lines)
    {
        // This is called again for every attempt, first perhaps with a surface of the graphics card. From
        // the first picture on, the format stays, and libVLC converts what comes later to it.
        if (!m_frames) {
            m_width = int(*width);
            m_height = int(*height);
            readTrack(int(*width), int(*height));
            const std::string offered(chroma, 4);
            m_isRgb = std::ranges::any_of(RgbChromas, [&](const char *c) { return offered == c; });
            const Chroma *found = std::ranges::find_if(Chromas, [&](const Chroma &c) { return offered == c.vlc; });
            if (found == std::end(Chromas))
                found = Chromas;
            m_request = m_isRgb ? "RV32" : found->request;
            m_fullRange = !m_isRgb && found->fullRange;
            m_format = xvFindFormat(m_isRgb ? "yuv444p10le" : found->format);
            m_layout = xvFrameLayout(*m_format, m_width, m_height);
            m_picture.resize(m_isRgb ? size_t(m_width) * size_t(m_height) * 4 : m_layout.size);
            m_packed.resize(m_isRgb ? m_layout.size : 0);
        }
        std::memcpy(chroma, m_request, 4);
        *width = unsigned(m_width);
        *height = unsigned(m_height);
        if (m_isRgb) {
            pitches[0] = unsigned(m_width) * 4;
            lines[0] = unsigned(m_height);
        } else {
            for (size_t i = 0; i < m_layout.planes.size(); ++i) {
                pitches[i] = unsigned(m_layout.planes[i].stride);
                lines[i] = unsigned(m_layout.planes[i].rows);
            }
        }
        return 1;
    }

    // The size that is offered contains the padding of the codec; the track has the real one
    void readTrack(int codedWidth, int codedHeight)
    {
        libvlc_media_track_t **tracks = nullptr;
        const unsigned count = libvlc_media_tracks_get(m_media, &tracks);
        for (unsigned i = 0; i < count; ++i) {
            const libvlc_media_track_t &t = *tracks[i];
            if (t.i_type != libvlc_track_video || !t.video->i_width || !t.video->i_height)
                continue;
            int w = int(t.video->i_width), h = int(t.video->i_height);
            if (t.video->i_orientation >= libvlc_video_orient_left_top)
                std::swap(w, h);
            if (w <= codedWidth && h <= codedHeight && codedWidth - w < 128 && codedHeight - h < 128) {
                m_width = w;
                m_height = h;
            }
            if (t.video->i_frame_rate_num && t.video->i_frame_rate_den)
                m_rate = {int(t.video->i_frame_rate_num), int(t.video->i_frame_rate_den)};
            m_codec.clear();
            for (int b = 0; b < 4; ++b)
                if (const char c = char(t.i_codec >> (8 * b)); c > ' ')
                    m_codec += char(std::tolower(static_cast<unsigned char>(c)));
            break;
        }
        if (count)
            libvlc_media_tracks_release(tracks, count);
    }

    static void *onLock(void *opaque, void **planes)
    {
        auto *self = static_cast<Recorder *>(opaque);
        if (self->m_isRgb) {
            planes[0] = self->m_picture.data();
        } else {
            for (size_t i = 0; i < self->m_layout.planes.size(); ++i)
                planes[i] = self->m_picture.data() + self->m_layout.planes[i].offset;
        }
        return nullptr;
    }

    static void onDisplay(void *opaque, void *) { static_cast<Recorder *>(opaque)->store(); }

    void store()
    {
        if (m_finished || m_diskFull || m_enough)
            return;
        // libVLC shows a picture again if the next one takes longer than 80 ms
        const auto now = Clock::now();
        if (m_frames > 0 && now - m_stored > std::chrono::milliseconds(70) && m_picture == m_last)
            return;
        m_stored = now;
        const std::vector<uint8_t> *bytes = &m_picture;
        if (m_isRgb) {
            const XvAv<AVFrame> frame(av_frame_alloc());
            frame->format = AV_PIX_FMT_BGR0;
            frame->width = m_width;
            frame->height = m_height;
            frame->data[0] = m_picture.data();
            frame->linesize[0] = m_width * 4;
            std::string error;
            const XvPicture picture = m_converter.convert(*frame, error);
            if (!picture.isValid())
                return;
            xvPack(picture, *m_format, m_layout, m_packed.data());
            bytes = &m_packed;
        }
        if (m_head.size() < EdgeSize)
            m_head.push_back(*bytes);
        m_tail.push_back(*bytes);
        if (m_tail.size() > EdgeSize)
            m_tail.pop_front();
        if (m_part != Part::All) {
            m_enough = m_part == Part::Start && m_head.size() == EdgeSize;
            m_last = m_picture;
            ++m_frames;
            return;
        }
        if (m_frames == 0)
            m_out.seekp(std::streamoff(bytes->size()));
        std::error_code failed;
        if (m_frames % 16 == 0) {
            const auto space = std::filesystem::space(m_path.parent_path(), failed);
            if (!failed && space.available < m_options.keepFree + 16 * bytes->size()) {
                m_diskFull = true;
                return;
            }
        }
        m_out.write(reinterpret_cast<const char *>(bytes->data()), std::streamsize(bytes->size()));
        if (!m_out) {
            m_diskFull = true;
            return;
        }
        m_last = m_picture;
        ++m_frames;
        // libVLC's own option for the end discards pictures that it has not shown yet
        m_enough = m_options.duration > 0 && double(m_frames) >= m_options.duration * m_rate.value() - 0.01;
    }

    const XvVlcOptions &m_options;
    const XvProgressFunction m_progress;
    const Part m_part;
    std::vector<std::vector<uint8_t>> m_head;
    std::deque<std::vector<uint8_t>> m_tail;
    std::vector<std::string> m_mediaOptions;
    std::filesystem::path m_path;
    std::ofstream m_out;
    libvlc_instance_t *m_vlc = nullptr;
    libvlc_media_t *m_media = nullptr;
    libvlc_media_player_t *m_player = nullptr;

    std::atomic<bool> m_ended{false}, m_finished{false}, m_diskFull{false}, m_enough{false};
    bool m_canceled = false, m_stopped = false, m_timedOut = false;
    std::atomic<int64_t> m_frames{0};

    const XvFormat *m_format = nullptr;
    XvFrameLayout m_layout;
    const char *m_request = "I420";
    bool m_isRgb = false, m_fullRange = false;
    int m_width = 0, m_height = 0;
    XvRational m_rate;
    std::string m_codec;
    std::vector<uint8_t> m_picture, m_last, m_packed;
    Clock::time_point m_stored{};
    XvFrameConverter m_converter;
};

class VlcSource final : public XvSource {
public:
    VlcSource(XvSourceInfo info, std::shared_ptr<CacheFile> cache, int64_t offset) : m_cache(std::move(cache)), m_offset(offset)
    {
        m_info = std::move(info);
    }

    bool openCache(std::string &error)
    {
        XvRawOptions raw;
        raw.format = m_info.format;
        raw.width = m_info.width;
        raw.height = m_info.height;
        raw.frameRate = m_info.frameRate;
        raw.color = m_info.color;
        raw.offset = m_offset;
        m_raw = xvOpenRaw(fromPath(m_cache->path), raw, error);
        return m_raw != nullptr;
    }

    XvPicture read(int64_t frame, std::string &error) override { return m_raw->read(frame, error); }

    std::unique_ptr<XvSource> clone(std::string &error) const override
    {
        auto copy = std::make_unique<VlcSource>(m_info, m_cache, m_offset);
        if (!copy->openCache(error))
            return nullptr;
        return copy;
    }

private:
    std::shared_ptr<CacheFile> m_cache; // first: the file is closed before it is deleted
    int64_t m_offset;
    std::unique_ptr<XvSource> m_raw;
};

// On a busy computer, libVLC may discard the first or the last picture: it empties its output when
// it has read enough in advance and at the end, even if a picture still waits there to be shown.
// The others always come. So both ends of a file are played again and what is missing is added.
struct Added {
    int before = 0, after = 0;
};
Added addLostEdges(const std::string &location, const XvVlcOptions &options, const Recorder &recorder, const std::filesystem::path &file)
{
    Added added;
    std::error_code failed;
    if (options.speed != 1 || recorder.frames() < 2 || recorder.diskFull() || location.find("://") != std::string::npos
        || !std::filesystem::exists(toPath(location), failed))
        return added;
    const auto write = [&](const std::vector<uint8_t> &picture, bool atEnd) {
        std::fstream out(file, std::ios::binary | std::ios::in | std::ios::out);
        out.seekp(0, atEnd ? std::ios::end : std::ios::beg);
        out.write(reinterpret_cast<const char *>(picture.data()), std::streamsize(picture.size()));
        out.close();
        return bool(out);
    };
    XvVlcOptions again = options;
    again.duration = 0;
    std::string ignored;
    for (int look = 0; look < 2 && options.start <= 0 && !added.before; ++look) {
        Recorder start(again, {}, Recorder::Part::Start);
        if (start.run(location, {}, ignored) && start.head().size() > 1 && start.format() == recorder.format()
            && start.head()[0] != recorder.head()[0] && start.head()[1] == recorder.head()[0])
            added.before = write(start.head()[0], false);
    }
    if (recorder.playedToEnd()) {
        again.start = std::max(options.start + double(recorder.frames()) / std::max(recorder.rate().value(), 1.0) - 1.5, 0.0);
        Recorder end(again, {}, Recorder::Part::End);
        if (end.run(location, {}, ignored) && end.format() == recorder.format()) {
            const auto &tail = end.tail();
            size_t at = tail.size();
            while (at > 0 && tail[at - 1] != recorder.tail().back())
                --at;
            for (; at > 0 && at < tail.size() && write(tail[at], true); ++at)
                ++added.after;
        }
    }
    return added;
}

} // namespace

std::unique_ptr<XvSource> xvOpenVlc(const std::string &location, const XvVlcOptions &options, const XvProgressFunction &progress, std::string &error)
{
    std::error_code failed;
    const std::filesystem::path directory = options.cacheDirectory.empty() ? std::filesystem::temp_directory_path(failed)
                                                                           : toPath(options.cacheDirectory);
    removeOldFiles(directory);
    static std::atomic<int> number{0};
    const auto cache = std::make_shared<CacheFile>();
    cache->path = directory / (CachePrefix + std::to_string(processId()) + "-" + std::to_string(++number) + ".cache");

    error.clear();
    Recorder recorder(options, progress, Recorder::Part::All);
    if (!recorder.run(location, cache->path, error))
        return nullptr;
    const Added added = addLostEdges(location, options, recorder, cache->path);
    XvSourceInfo info;
    info.path = location;
    info.engine = XvEngine::LibVlc;
    info.codec = recorder.codec();
    info.format = recorder.format();
    info.storedAs = info.format->id;
    info.width = recorder.width();
    info.height = recorder.height();
    info.frameRate = recorder.rate();
    info.frameCount = recorder.frames() + added.before + added.after;
    if (recorder.fullRange())
        info.color.range = XvRange::Full;
    if (recorder.diskFull())
        info.note = "The disk is almost full. Only the first " + std::to_string(info.frameCount) + " frames were imported.";
    const auto offset = int64_t(added.before ? 0 : recorder.head().front().size());
    auto source = std::make_unique<VlcSource>(info, cache, offset);
    if (!source->openCache(error))
        return nullptr;
    return source;
}

std::string xvMediaVersions()
{
    std::string vlc = libvlc_get_version(); // "3.0.20 Vetinari"
    return std::string("FFmpeg ") + av_version_info() + ", libVLC " + vlc.substr(0, vlc.find(' '));
}

} // namespace xv
