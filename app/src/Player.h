#pragma once

#include <XvMedia/XvSource.h>
#include <XvPixel/XvProcessor.h>
#include <XvPixel/XvRender.h>

#include <QImage>
#include <QObject>
#include <QPoint>
#include <QSize>
#include <QTimer>

#include <chrono>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>

enum class ViewMode { Source, Split, Result };

// What the window shows of a picture
struct ViewRequest {
    ViewMode mode = ViewMode::Result;
    double split = 0.5;  // where the result begins, as a part of the width
    xv::XvRectF part;    // visible part in pixels of the source or, in the other modes, of the result
    QSize pixels;        // size of this part on the screen
    xv::XvRenderSettings render;
    bool sameAs(const ViewRequest &o) const
    {
        return mode == o.mode && split == o.split && part.x == o.part.x && part.y == o.part.y && part.width == o.part.width
            && part.height == o.part.height && pixels == o.pixels && render == o.render;
    }
};

struct ShownFrame {
    int64_t frame = -1;
    xv::XvPicture source, result;
    // While playing, `result` can be less than the whole result (XvPreview) or missing, if only the source is shown
    xv::XvRectF area;    // what it shows of the whole result
    QSize whole;         // size of the whole result
    bool reduced = false; // made smaller: its samples are not those of the whole result
    // Where the pixel (x, y) of the whole result is in `result`
    std::optional<QPoint> inResult(int x, int y) const
    {
        const QPoint at(x - int(area.x), y - int(area.y));
        if (reduced || !result.isValid() || at.x() < 0 || at.y() < 0 || at.x() >= result.width() || at.y() >= result.height())
            return {};
        return at;
    }
    QImage image;
    ViewRequest view;      // that the image was made for
    int64_t frameCount = 0; // can become smaller when the end of the video is reached
    QString error;
};

// Reads, converts and shows frames. Reading and converting have a thread each, so that a frame
// is converted while the next one is decoded. All functions belong to the thread of the window.
class Player : public QObject {
    Q_OBJECT

public:
    explicit Player(QObject *parent = nullptr);
    ~Player() override;

    void setSource(std::shared_ptr<xv::XvSource> source); // nullptr closes it
    std::shared_ptr<xv::XvSource> source() const { return m_source; }
    // `tags` replace what the file says about its colours
    void setSettings(const xv::XvProcessSettings &settings, const xv::XvColorInfo &tags);
    void setView(const ViewRequest &view);
    void setRange(int64_t first, int64_t last); // that is played
    void setLoop(bool on);
    void setSpeed(double speed);
    // Leaves out frames to stay in time; otherwise every frame is shown, maybe too slowly
    void setDropping(bool on);

    void seek(int64_t frame);
    void play();
    void pause();
    bool isPlaying() const { return m_playing; }
    const ShownFrame &shown() const { return m_shown; }

signals:
    void frameShown();
    void playingChanged(bool playing);
    void measured(double framesPerSecond, int dropped); // once per second while playing

private:
    using Clock = std::chrono::steady_clock;
    struct Job {
        int64_t frame = -1;
        uint64_t generation = 0, sourceId = 0;
        double time = 0; // since the start of playing
        bool last = false;
        xv::XvPicture picture;
        std::string error;
        int64_t frameCount = 0;
    };
    struct Ready {
        Job job;
        ShownFrame shown;
    };

    void readLoop();
    void renderLoop();
    void present();
    void restart(int64_t frame); // with m_mutex
    Clock::time_point dueTime(double time) const;
    static QImage draw(xv::XvRenderer &renderer, const ShownFrame &frame, const xv::XvProcessSettings &settings);

    mutable std::mutex m_mutex;
    std::condition_variable m_readerWake, m_rendererWake;
    bool m_quit = false;

    std::shared_ptr<xv::XvSource> m_source;
    uint64_t m_sourceId = 0, m_generation = 0;
    int64_t m_wanted = -1; // while paused
    bool m_playing = false;
    int64_t m_next = 0; // while playing
    double m_loopTime = 0, m_startTime = 0;
    bool m_readEnd = false;
    int64_t m_first = 0, m_last = 0;
    bool m_loop = false, m_dropping = true;
    double m_speed = 1;

    std::deque<Job> m_read;
    std::deque<Ready> m_ready;
    Job m_current; // for drawing again while paused
    bool m_redraw = false;
    std::shared_ptr<const xv::XvProcessor> m_processor;
    xv::XvColorInfo m_tags;
    ViewRequest m_view;

    bool m_clockRuns = false;
    Clock::time_point m_clockStart;
    int m_dropped = 0;
    Clock::duration m_readTime{}, m_renderTime{}; // that a frame needs, an average

    ShownFrame m_shown; // only used by the thread of the window
    QTimer m_timer;
    Clock::time_point m_measureStart;
    int m_measured = 0;

    std::thread m_reader, m_renderer;
};
