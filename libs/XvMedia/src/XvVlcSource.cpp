#include "XvFFmpeg.h"
#include "XvFile.h"
#include "XvMedia/XvSource.h"
#include "XvMissing.h"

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
#include <cstdarg>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <optional>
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

// To recognize pictures without keeping them
uint64_t hashOf(const std::vector<uint8_t> &bytes)
{
    uint64_t lanes[4] = {1, 2, 3, 4};
    const auto mix = [](uint64_t &lane, uint64_t value) {
        lane = (lane ^ value) * 0x9E3779B97F4A7C15ull;
        lane ^= lane >> 29;
    };
    size_t i = 0;
    for (; i + 32 <= bytes.size(); i += 32)
        for (size_t k = 0; k < 4; ++k) {
            uint64_t v;
            std::memcpy(&v, bytes.data() + i + 8 * k, 8);
            mix(lanes[k], v);
        }
    for (; i < bytes.size(); ++i)
        mix(lanes[i % 4], bytes[i]);
    for (size_t k = 1; k < 4; ++k)
        mix(lanes[0], lanes[k]);
    return lanes[0];
}

// A frame of the video
struct Shown {
    int64_t slot = 0; // the picture in the temporary file
    uint64_t hash = 0;
    bool same = false; // as the frame before
};

double secondsBetween(Clock::time_point from, Clock::time_point to) { return std::chrono::duration<double>(to - from).count(); }

// What libVLC says about a video, as far as it knows
struct Track {
    int width = 0, height = 0; // 0: unknown
    XvRational rate;
    bool rateKnown = false;
    XvRational pixelAspect{1, 1};
    std::string codec;
};

class Recorder {
public:
    enum class Part {
        All,   // is written to a file
        Start, // only the first pictures, for edge()
        End    // everything from the start time on; edge() has the last ones
    };
    Recorder(const XvVlcOptions &options, const XvProgressFunction &progress, Part part) : m_options(options), m_progress(progress), m_part(part) {}
    ~Recorder()
    {
        close();
        if (m_vlc) {
            libvlc_log_unset(m_vlc);
            libvlc_release(m_vlc);
        }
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
                                              // With several threads libVLC does not wait for the last pictures. In a
                                              // hurry it leaves out pictures when the computer is busy.
                                              "--avcodec-threads=1", "--avcodec-hw=none", "--no-avcodec-hurry-up",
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
        libvlc_log_set(m_vlc, onLog, this);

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
    bool fullRange() const { return m_fullRange; }
    bool diskFull() const { return m_diskFull; }
    XvRational rate() const { return m_track.rateKnown ? m_track.rate : measuredRate(); }
    const std::string &codec() const { return m_track.codec; }
    XvRational pixelAspect() const { return m_track.pixelAspect; }
    bool sizeKnown() const { return m_track.width > 0; }
    // What another run of the same video has found out
    void setTrack(const Recorder &other)
    {
        m_track = other.m_track;
        m_looked = other.m_looked;
    }
    // Only after run():
    const std::vector<Shown> &shown() const { return m_shown; }
    const std::vector<size_t> &doubts() const { return m_doubts; } // after these frames came the same picture, perhaps only a repetition
    const std::deque<std::vector<uint8_t>> &edge() const { return m_edge; } // the first or the last pictures, not with Part::All
    bool playedToEnd() const { return m_ended && !m_canceled && !m_stopped && !m_enough && !m_diskFull; }
    std::optional<int64_t> expected() const { return m_expected; } // how many frames there should be, if that is known
    bool tooSlow() const { return m_late > 0 || m_resets > 0; } // libVLC has reported it
    static constexpr size_t EdgeSize = 8;

private:
    // Takes over the media
    void play(libvlc_media_t *media)
    {
        m_media = media;
        if (m_options.start > 0)
            libvlc_media_add_option(media, (":start-time=" + std::to_string(m_options.start)).c_str());
        for (const std::string &o : m_mediaOptions)
            libvlc_media_add_option(media, o.c_str());
        if (m_part != Part::Start) // see showRest()
            libvlc_media_add_option(media, ":play-and-pause");
        // With "dr", older decoders such as RPZA, AMV and Bink draw into pictures that are still to be shown. But
        // some pictures with a palette only come that way.
        for (const char *direct : {":no-avcodec-dr", ":avcodec-dr"}) {
            libvlc_media_add_option(media, direct);
            playOnce(media);
            if (m_lookFirst) {
                m_lookFirst = false;
                m_looked = true;
                m_track = look(media, direct);
                playOnce(media);
            }
            if (m_frames > 0 || !m_ended || !hasVideo(media))
                break;
        }
    }

    static bool hasVideo(libvlc_media_t *media)
    {
        libvlc_media_track_t **tracks = nullptr;
        const unsigned count = libvlc_media_tracks_get(media, &tracks);
        const bool found = std::any_of(tracks, tracks + count, [](const libvlc_media_track_t *t) { return t->i_type == libvlc_track_video; });
        if (count)
            libvlc_media_tracks_release(tracks, count);
        return found;
    }

    void playOnce(libvlc_media_t *media)
    {
        if (m_canceled || m_stopped)
            return;
        if (m_player)
            libvlc_media_player_release(m_player);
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
        while (!m_ended && !m_diskFull && !m_lookFirst) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            const int64_t frames = m_frames;
            if (libvlc_media_player_get_state(m_player) == libvlc_Paused) { // at the end
                m_ended = true;
                if (frames > 0 && !m_enough)
                    showRest();
                break;
            }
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
        libvlc_media_stats_t stats{}; // only up to date after the stop
        if (m_part == Part::All && m_options.start <= 0 && playedToEnd() && libvlc_media_get_stats(m_media, &stats))
            m_expected = expectedFrames(stats.i_decoded_video, m_frames, m_late, int64_t(m_doubts.size()), tooSlow());
    }

    // At its end libVLC would close its output even if the last picture still waits there for its time. So it
    // makes a pause instead, in which the pictures that are left can be shown one by one.
    void showRest()
    {
        m_held = true;
        const auto begin = Clock::now();
        int64_t frames = m_frames, repeated = m_doubtCount;
        // A step without a new picture shows the last one again. After some of these there is nothing left.
        for (int steps = 0; steps < 6 || m_doubtCount - repeated < 5; ++steps) {
            if (secondsBetween(begin, Clock::now()) > 8)
                break;
            libvlc_media_player_next_frame(m_player);
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            if (m_frames != frames) {
                frames = m_frames;
                repeated = m_doubtCount;
                steps = 0;
            }
        }
    }

    static void onLog(void *self, int, const libvlc_log_t *, const char *format, va_list)
    {
        if (std::strstr(format, "dropping frame"))
            ++static_cast<Recorder *>(self)->m_late;
        else if (std::strstr(format, "ES_OUT_RESET_PCR called"))
            ++static_cast<Recorder *>(self)->m_resets;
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
            if (const Track track = trackOf(m_media); track.width)
                m_track = track;
            if (!m_track.width && !m_looked) {
                m_lookFirst = true; // play() starts again when it knows the size
                return 0;
            }
            m_width = int(*width);
            m_height = int(*height);
            if (m_track.width && m_track.width <= m_width && m_track.height <= m_height && m_width - m_track.width < 128
                && m_height - m_track.height < 128) {
                m_width = m_track.width;
                m_height = m_track.height;
            }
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

    static Track trackOf(libvlc_media_t *media)
    {
        Track track;
        libvlc_media_track_t **tracks = nullptr;
        const unsigned count = libvlc_media_tracks_get(media, &tracks);
        for (unsigned i = 0; i < count; ++i) {
            const libvlc_media_track_t &t = *tracks[i];
            if (t.i_type != libvlc_track_video || !t.video->i_width || !t.video->i_height)
                continue;
            track.width = int(t.video->i_width);
            track.height = int(t.video->i_height);
            if (t.video->i_sar_num && t.video->i_sar_den)
                track.pixelAspect = {int(t.video->i_sar_num), int(t.video->i_sar_den)};
            if (t.video->i_orientation >= libvlc_video_orient_left_top) {
                std::swap(track.width, track.height);
                std::swap(track.pixelAspect.num, track.pixelAspect.den);
            }
            if (t.video->i_frame_rate_num && t.video->i_frame_rate_den) {
                track.rate = {int(t.video->i_frame_rate_num), int(t.video->i_frame_rate_den)};
                if (const XvRational usual = xvFrameRate(track.rate.value()); usual.den != 1000) // 500000/16683 is 30000/1001
                    track.rate = usual;
                track.rateKnown = true;
            }
            for (int b = 0; b < 4; ++b)
                if (const char c = char(t.i_codec >> (8 * b)); c > ' ')
                    track.codec += char(std::tolower(static_cast<unsigned char>(c)));
            break;
        }
        if (count)
            libvlc_media_tracks_release(tracks, count);
        return track;
    }

    // libVLC offers a size that contains the padding of the codec and stretches the picture to it if it is not told
    // the real one. That one is in the track, but with transport streams, discs and others only when libVLC reads
    // on after the first picture. So this plays the beginning only to find it out.
    Track look(libvlc_media_t *media, const char *direct)
    {
        struct Canvas {
            std::vector<uint8_t> pixels;
            std::atomic<bool> shown{false}, ended{false};
        } canvas;
        libvlc_media_t *copy = libvlc_media_duplicate(media);
        for (const char *o : {direct, ":file-caching=100", ":network-caching=300", ":disc-caching=100", ":live-caching=100"}) // do not read everything at once
            libvlc_media_add_option(copy, o);
        for (const std::string &o : m_mediaOptions)
            libvlc_media_add_option(copy, o.c_str());
        libvlc_media_player_t *player = libvlc_media_player_new_from_media(copy);
        libvlc_video_set_callbacks(
            player,
            [](void *self, void **planes) -> void * {
                planes[0] = static_cast<Canvas *>(self)->pixels.data();
                return nullptr;
            },
            nullptr, [](void *self, void *) { static_cast<Canvas *>(self)->shown = true; }, &canvas);
        libvlc_video_set_format_callbacks(
            player,
            [](void **self, char *chroma, unsigned *width, unsigned *height, unsigned *pitches, unsigned *lines) -> unsigned {
                *width = 64;
                *height = 32;
                std::memcpy(chroma, "RV32", 4);
                pitches[0] = 256;
                lines[0] = 32;
                static_cast<Canvas *>(*self)->pixels.resize(256 * 32 + 64);
                return 1;
            },
            nullptr);
        for (const libvlc_event_e type : {libvlc_MediaPlayerEndReached, libvlc_MediaPlayerEncounteredError})
            libvlc_event_attach(libvlc_media_player_event_manager(player), type,
                                [](const libvlc_event_t *, void *self) { static_cast<Canvas *>(self)->ended = true; }, &canvas);
        libvlc_media_player_play(player);
        const auto begin = Clock::now();
        Clock::time_point shown{};
        bool jumped = false;
        Track track;
        while (!canvas.ended && !m_canceled) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            track = trackOf(copy);
            if (track.width)
                break;
            const auto now = Clock::now();
            if (canvas.shown && shown == Clock::time_point{})
                shown = now;
            if (canvas.shown ? secondsBetween(shown, now) > 3 : secondsBetween(begin, now) > m_options.openTimeout)
                break;
            // Everything has been read already if the file is short
            if (canvas.shown && !jumped && secondsBetween(shown, now) > 0.2 && libvlc_media_player_is_seekable(player)) {
                libvlc_media_player_set_time(player, 0);
                jumped = true;
            }
            m_canceled = m_progress && m_progress({"Opening with libVLC", -1, 0}) == XvContinue::Cancel;
        }
        libvlc_media_player_stop(player);
        libvlc_media_player_release(player);
        libvlc_media_release(copy);
        return track;
    }

    // For streams that do not say it: from the times at which the pictures came. That is not exact, so only the
    // usual rates count.
    XvRational measuredRate() const
    {
        const double seconds = secondsBetween(m_firstStored, m_lastStored) * m_options.speed;
        if (m_inTime < 10 || seconds < 0.3)
            return {25, 1};
        const double fps = double(m_inTime) / seconds;
        double best = 25;
        for (const double usual : {5.0, 10.0, 12.5, 15.0, 20.0, 25.0, 30.0, 50.0, 60.0, 100.0, 120.0})
            if (std::fabs(fps / usual - 1) < 0.06 && std::fabs(fps - usual) < std::fabs(fps - best))
                best = usual;
        return xvFrameRate(best);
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
        const auto now = Clock::now();
        const double sinceCall = secondsBetween(m_called, now), sinceStored = secondsBetween(m_stored, now);
        const uint64_t hash = hashOf(m_picture);
        const bool same = m_frames > 0 && hash == m_shown.back().hash;
        m_called = now;
        // libVLC shows a picture again if no other one has come for about 80 ms. With few frames per second it always
        // does, but the next frame comes when it is due, even if it looks the same.
        if (same && (m_held || sinceCall > 0.055)) {
            const double interval = 1 / std::max(rate().value(), 0.01);
            if (m_held || interval < 0.081 || sinceStored < 0.9 * interval) {
                m_doubts.push_back(m_shown.size() - 1);
                ++m_doubtCount;
                return;
            }
        }
        if (!m_frames)
            m_firstStored = now;
        else if (!m_held)
            m_lastStored = now, ++m_inTime;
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
        if (m_part != Part::All) {
            m_edge.push_back(*bytes);
            if (m_edge.size() > EdgeSize)
                m_edge.pop_front();
            m_shown.push_back({-1, hash, same});
            ++m_frames;
            m_enough = m_part == Part::Start && m_edge.size() == EdgeSize;
            return;
        }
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
        m_shown.push_back({m_frames, hash, same});
        ++m_frames;
        // libVLC's own option for the end discards pictures that it has not shown yet
        m_enough = m_options.duration > 0 && double(m_frames) >= m_options.duration * rate().value() - 0.01;
    }

    const XvVlcOptions &m_options;
    const XvProgressFunction m_progress;
    const Part m_part;
    std::vector<Shown> m_shown;
    std::vector<size_t> m_doubts;
    std::deque<std::vector<uint8_t>> m_edge;
    std::optional<int64_t> m_expected;
    std::vector<std::string> m_mediaOptions;
    std::filesystem::path m_path;
    std::ofstream m_out;
    libvlc_instance_t *m_vlc = nullptr;
    libvlc_media_t *m_media = nullptr;
    libvlc_media_player_t *m_player = nullptr;

    std::atomic<bool> m_ended{false}, m_finished{false}, m_diskFull{false}, m_enough{false}, m_held{false};
    std::atomic<int64_t> m_doubtCount{0}, m_late{0}, m_resets{0};
    bool m_canceled = false, m_stopped = false, m_timedOut = false;
    std::atomic<int64_t> m_frames{0};

    const XvFormat *m_format = nullptr;
    XvFrameLayout m_layout;
    const char *m_request = "I420";
    bool m_isRgb = false, m_fullRange = false;
    int m_width = 0, m_height = 0;
    Track m_track;
    bool m_looked = false;                 // look() was called
    std::atomic<bool> m_lookFirst{false}; // it has to be called
    std::vector<uint8_t> m_picture, m_packed;
    Clock::time_point m_called{}, m_stored{}, m_firstStored{}, m_lastStored{};
    int64_t m_inTime = 0; // pictures from m_firstStored to m_lastStored, for measuredRate()
    XvFrameConverter m_converter;
};

class VlcSource final : public XvSource {
public:
    // The picture of frame i is the one at slots[i] in the file
    VlcSource(XvSourceInfo info, std::shared_ptr<CacheFile> cache, std::shared_ptr<const std::vector<int64_t>> slots)
        : m_cache(std::move(cache)), m_slots(std::move(slots))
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
        m_raw = xvOpenRaw(fromPath(m_cache->path), raw, error);
        return m_raw != nullptr;
    }

    XvPicture read(int64_t frame, std::string &error) override
    {
        if (frame < 0 || frame >= int64_t(m_slots->size())) {
            error = "There is no frame " + std::to_string(frame);
            return {};
        }
        return m_raw->read((*m_slots)[size_t(frame)], error);
    }

    std::unique_ptr<XvSource> clone(std::string &error) const override
    {
        auto copy = std::make_unique<VlcSource>(m_info, m_cache, m_slots);
        if (!copy->openCache(error))
            return nullptr;
        return copy;
    }

private:
    std::shared_ptr<CacheFile> m_cache; // first: the file is closed before it is deleted
    std::shared_ptr<const std::vector<int64_t>> m_slots;
    std::unique_ptr<XvSource> m_raw;
};

// Makes the list of the frames complete as far as possible. The result is how many are missing after that.
int64_t complete(const std::string &location, const XvVlcOptions &options, const Recorder &recorder, const std::filesystem::path &file,
                 std::vector<Shown> &shown)
{
    const std::optional<int64_t> expected = recorder.expected();
    const auto missing = [&] { return expected ? *expected - int64_t(shown.size()) : 0; };

    // Repetitions that were none, where the picture stands still
    if (missing() > 0) {
        std::vector<size_t> take;
        const std::vector<size_t> &doubts = recorder.doubts();
        for (size_t k = doubts.size(); k-- > 0 && int64_t(take.size()) < missing();)
            if (const size_t i = doubts[k]; shown[i].same || (i + 1 < shown.size() && shown[i + 1].same) || shown.size() == 1)
                take.push_back(i);
        for (const size_t i : take) { // from the end on, so that the numbers stay right
            Shown again = shown[i];
            again.same = true;
            shown.insert(shown.begin() + std::ptrdiff_t(i) + 1, again);
        }
    }
    // Frames that were only repetitions
    for (size_t i = shown.size(); i-- > 1 && missing() < 0;)
        if (shown[i].same)
            shown.erase(shown.begin() + std::ptrdiff_t(i));

    // On a busy computer, libVLC may lose a picture at the start, rarely at the end: play that part again
    std::error_code failed;
    if (options.speed != 1 || shown.size() < 2 || recorder.diskFull() || location.find("://") != std::string::npos
        || !std::filesystem::exists(toPath(location), failed))
        return std::max<int64_t>(missing(), 0);
    int64_t slots = int64_t(recorder.shown().size());
    const auto playAgain = [&](Recorder::Part part) {
        XvVlcOptions again = options;
        again.duration = 0;
        if (part == Recorder::Part::End)
            again.start = std::max(options.start + double(shown.size()) / std::max(recorder.rate().value(), 1.0) - 1.5, 0.0);
        Recorder other(again, {}, part);
        other.setTrack(recorder);
        std::string ignored;
        if (!other.run(location, {}, ignored) || other.format() != recorder.format() || other.width() != recorder.width() || other.height() != recorder.height())
            return;
        const bool atStart = part == Recorder::Part::Start;
        const size_t count = std::min(shown.size(), Recorder::EdgeSize + 4), first = atStart ? 0 : shown.size() - count;
        std::vector<uint64_t> have, theirs;
        for (size_t i = 0; i < count; ++i)
            have.push_back(shown[first + i].hash);
        const std::vector<Shown> &all = other.shown();
        for (size_t i = 0; i < other.edge().size(); ++i)
            theirs.push_back(all[(atStart ? 0 : all.size() - other.edge().size()) + i].hash);
        const auto found = findMissing(have, theirs, atStart);
        for (size_t k = found.size(); k-- > 0;) {
            if (expected && missing() <= 0)
                break;
            const std::vector<uint8_t> &picture = other.edge()[found[k].second];
            std::ofstream out(file, std::ios::binary | std::ios::app);
            out.write(reinterpret_cast<const char *>(picture.data()), std::streamsize(picture.size()));
            out.close();
            if (!out)
                return;
            shown.insert(shown.begin() + std::ptrdiff_t(first + found[k].first), {slots++, theirs[found[k].second], false});
        }
    };
    if (options.start <= 0)
        for (int look = 0; look < 3 && (expected ? missing() > 0 : look < 2); ++look)
            playAgain(Recorder::Part::Start);
    if (expected && missing() > 0)
        playAgain(Recorder::Part::End);
    return std::max<int64_t>(missing(), 0);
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
    std::vector<Shown> shown = recorder.shown();
    const int64_t missing = complete(location, options, recorder, cache->path, shown);
    XvSourceInfo info;
    info.path = location;
    info.engine = XvEngine::LibVlc;
    info.codec = recorder.codec();
    info.format = recorder.format();
    info.storedAs = info.format->id;
    info.width = recorder.width();
    info.height = recorder.height();
    info.frameRate = recorder.rate();
    info.pixelAspect = recorder.pixelAspect();
    info.frameCount = int64_t(shown.size());
    if (recorder.fullRange())
        info.color.range = XvRange::Full;
    if (recorder.diskFull())
        info.note = "The disk is almost full. Only the first " + std::to_string(info.frameCount) + " frames were imported.";
    else if (missing > 0)
        info.note = (missing == 1 ? "1 frame is missing" : std::to_string(missing) + " frames are missing")
            + (options.speed != 1 ? std::string(" because of the higher speed.")
                                  : std::string(", because the computer was too busy during the import. Importing the video again may help."));
    else if (!recorder.expected() && recorder.tooSlow())
        info.note = "Some frames are probably missing, because the computer or the source was too slow.";
    else if (!recorder.sizeKnown())
        info.note = "libVLC does not say how large the pictures are. They may be stretched by a few pixels.";
    const auto slots = std::make_shared<std::vector<int64_t>>();
    for (const Shown &frame : shown)
        slots->push_back(frame.slot);
    auto source = std::make_unique<VlcSource>(info, cache, slots);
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
