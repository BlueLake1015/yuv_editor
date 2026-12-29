#include "Player.h"

#include <algorithm>
#include <cmath>

using namespace xv;

Player::Player(QObject *parent) : QObject(parent), m_processor(std::make_shared<XvProcessor>())
{
    m_timer.setTimerType(Qt::PreciseTimer);
    m_timer.setSingleShot(true);
    connect(&m_timer, &QTimer::timeout, this, &Player::present);
    m_reader = std::thread([this] { readLoop(); });
    m_renderer = std::thread([this] { renderLoop(); });
}

Player::~Player()
{
    {
        const std::lock_guard lock(m_mutex);
        m_quit = true;
    }
    m_readerWake.notify_all();
    m_rendererWake.notify_all();
    m_reader.join();
    m_renderer.join();
}

void Player::setSource(std::shared_ptr<XvSource> source)
{
    pause();
    const std::lock_guard lock(m_mutex);
    m_source = std::move(source);
    ++m_sourceId;
    m_current = {};
    m_shown = {};
    m_first = 0;
    m_last = m_source ? m_source->info().frameCount - 1 : 0;
    m_wanted = -1;
    m_read.clear();
    m_ready.clear();
}

void Player::setSettings(const XvProcessSettings &settings, const XvColorInfo &tags)
{
    const std::lock_guard lock(m_mutex);
    if (m_processor->settings() == settings && m_tags == tags)
        return;
    m_processor = std::make_shared<XvProcessor>(settings);
    m_tags = tags;
    m_redraw = true;
    m_rendererWake.notify_one();
}

void Player::setView(const ViewRequest &view)
{
    const std::lock_guard lock(m_mutex);
    if (m_view.sameAs(view))
        return;
    m_view = view;
    m_redraw = true;
    m_rendererWake.notify_one();
}

void Player::setRange(int64_t first, int64_t last)
{
    const std::lock_guard lock(m_mutex);
    m_first = first;
    m_last = last;
}

void Player::setLoop(bool on)
{
    const std::lock_guard lock(m_mutex);
    m_loop = on;
}

void Player::setDropping(bool on)
{
    const std::lock_guard lock(m_mutex);
    m_dropping = on;
}

void Player::setSpeed(double speed)
{
    const std::lock_guard lock(m_mutex);
    m_speed = speed;
    if (m_playing)
        restart(m_shown.frame);
}

void Player::restart(int64_t frame)
{
    ++m_generation;
    m_read.clear();
    m_ready.clear();
    m_next = frame;
    m_readEnd = false;
    m_loopTime = 0;
    m_startTime = m_source ? m_source->timeOf(frame) : 0;
    m_clockRuns = false;
    m_readerWake.notify_one();
    m_rendererWake.notify_one();
}

void Player::seek(int64_t frame)
{
    const std::lock_guard lock(m_mutex);
    if (!m_source)
        return;
    if (m_playing) {
        restart(frame);
    } else {
        m_wanted = frame;
        m_readerWake.notify_one();
    }
}

void Player::play()
{
    {
        const std::lock_guard lock(m_mutex);
        if (!m_source || m_playing)
            return;
        int64_t from = std::max<int64_t>(m_shown.frame, 0);
        if (from >= m_last && m_shown.frame >= 0) // again from the start
            from = m_first;
        m_playing = true;
        m_wanted = -1;
        m_dropped = 0;
        restart(from);
    }
    m_measureStart = Clock::now();
    m_measured = 0;
    emit playingChanged(true);
}

void Player::pause()
{
    {
        const std::lock_guard lock(m_mutex);
        if (!m_playing)
            return;
        m_playing = false;
        ++m_generation;
        m_read.clear();
        m_ready.clear();
        // The frame on the screen, not one that was prepared
        m_current.frame = m_shown.frame;
        m_current.sourceId = m_sourceId;
        m_current.picture = m_shown.source;
        m_current.frameCount = m_shown.frameCount;
        m_current.error.clear();
        m_redraw = m_shown.frame >= 0;
        m_rendererWake.notify_one();
    }
    m_timer.stop();
    emit playingChanged(false);
}

Player::Clock::time_point Player::dueTime(double time) const
{
    return m_clockStart + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(time / m_speed));
}

void Player::readLoop()
{
    std::unique_lock lock(m_mutex);
    for (;;) {
        m_readerWake.wait(lock, [&] {
            return m_quit || (m_source && ((!m_playing && m_wanted >= 0) || (m_playing && !m_readEnd && m_read.size() < 4)));
        });
        if (m_quit)
            return;
        const std::shared_ptr<XvSource> source = m_source;
        Job job;
        job.generation = m_generation;
        job.sourceId = m_sourceId;
        const bool playing = m_playing;
        if (playing) {
            // The range may be left behind, then the video is played to its end
            const int64_t end = m_next <= m_last ? m_last : source->info().frameCount - 1;
            if (m_dropping && m_clockRuns && source->info().engine != XvEngine::FFmpeg) // skipped without reading them
                while (m_next < end && dueTime(m_loopTime + source->timeOf(m_next + 1) - m_startTime) < Clock::now()) {
                    ++m_next;
                    ++m_dropped;
                }
            job.frame = m_next;
            job.time = m_loopTime + source->timeOf(m_next) - m_startTime;
            if (m_next < end) {
                ++m_next;
            } else if (m_loop) {
                m_loopTime = job.time + source->timeOf(1) - source->timeOf(0);
                m_startTime = source->timeOf(m_first);
                m_next = m_first;
            } else {
                job.last = m_readEnd = true;
            }
        } else {
            job.frame = m_wanted;
            m_wanted = -1;
        }
        lock.unlock();
        job.picture = source->read(job.frame, job.error);
        job.frameCount = source->info().frameCount;
        lock.lock();
        // While the slider is dragged, frames that are no longer wanted are shown nevertheless,
        // because otherwise nothing would move
        if (job.sourceId != m_sourceId || playing != m_playing || (playing && job.generation != m_generation))
            continue;
        if (playing && !job.picture.isValid() && !m_loop) {
            job.last = m_readEnd = true;
        }
        if (!playing)
            m_read.clear();
        m_read.push_back(std::move(job));
        m_rendererWake.notify_one();
    }
}

QImage Player::draw(XvRenderer &renderer, const ShownFrame &frame, const XvProcessSettings &settings)
{
    const ViewRequest &v = frame.view;
    if (v.pixels.isEmpty() || !frame.source.isValid())
        return {};
    QImage image(v.pixels, QImage::Format_RGB32);
    const XvPicture &main = v.mode == ViewMode::Source ? frame.source : frame.result;
    renderer.render(main, v.render, v.part, image.width(), image.height(), image.bits(), image.bytesPerLine());
    if (v.mode != ViewMode::Split)
        return image;
    // The source, cropped and scaled like the result, up to the dividing line
    const double line = v.split * frame.result.width();
    const int columns = std::clamp(int(std::lround((line - v.part.x) * image.width() / v.part.width)), 0, image.width());
    if (columns > 0) {
        const XvRect crop = settings.crop.isEmpty() ? XvRect{0, 0, frame.source.width(), frame.source.height()} : settings.crop;
        const double sx = double(crop.width) / frame.result.width(), sy = double(crop.height) / frame.result.height();
        XvRenderer other;
        other.render(frame.source, v.render,
                     {crop.x + v.part.x * sx, crop.y + v.part.y * sy, v.part.width * sx * columns / image.width(), v.part.height * sy}, columns,
                     image.height(), image.bits(), image.bytesPerLine());
    }
    return image;
}

void Player::renderLoop()
{
    XvRenderer renderer;
    std::shared_ptr<const XvProcessor> doneBy; // the settings that `result` was made with
    XvColorInfo doneTags;
    XvPicture result;
    int64_t doneFrame = -1;
    uint64_t doneSource = 0;

    int skipped = 0;
    std::unique_lock lock(m_mutex);
    for (;;) {
        m_rendererWake.wait(lock, [&] {
            return m_quit || (!m_read.empty() && m_ready.size() < 3) || (m_redraw && !m_playing && m_current.frame >= 0);
        });
        if (m_quit)
            return;
        const bool playing = m_playing;
        bool again = true;
        if (!m_read.empty() && m_ready.size() < 3) {
            m_current = std::move(m_read.front());
            m_read.pop_front();
            m_readerWake.notify_one();
            again = false;
            // Converting takes longer than showing: leave out what is too late. A few are shown
            // nevertheless, so that the picture never stands still.
            if (playing && m_dropping && m_clockRuns && !m_current.last && skipped < 7
                && dueTime(m_current.time) + std::chrono::milliseconds(15) < Clock::now()) {
                ++skipped;
                ++m_dropped;
                continue;
            }
            skipped = 0;
        }
        m_redraw = false;
        const Job job = m_current;
        const auto processor = m_processor;
        const XvColorInfo tags = m_tags;
        ShownFrame shown;
        shown.frame = job.frame;
        shown.view = m_view;
        shown.frameCount = job.frameCount;
        shown.error = QString::fromStdString(job.error);
        lock.unlock();

        shown.source = job.picture;
        if (shown.source.isValid()) {
            shown.source.color = xvOverrideColor(shown.source.color, tags);
            if (!again || processor != doneBy || !(tags == doneTags) || job.frame != doneFrame || job.sourceId != doneSource) {
                result = processor->process(shown.source);
                doneBy = processor;
                doneTags = tags;
                doneFrame = job.frame;
                doneSource = job.sourceId;
            }
            shown.result = result;
            shown.image = draw(renderer, shown, processor->settings());
        }

        lock.lock();
        if (job.sourceId != m_sourceId || playing != m_playing || (playing && job.generation != m_generation))
            continue;
        if (!playing)
            m_ready.clear();
        m_ready.push_back({job, std::move(shown)});
        QMetaObject::invokeMethod(this, &Player::present, Qt::QueuedConnection);
    }
}

void Player::present()
{
    bool finished = false, showed = false;
    int dropped = 0;
    {
        const std::lock_guard lock(m_mutex);
        const auto now = Clock::now();
        while (!m_ready.empty()) {
            Ready &front = m_ready.front();
            if (m_playing) {
                if (!m_clockRuns) {
                    m_clockRuns = true;
                    m_clockStart = now;
                    m_clockStart -= dueTime(front.job.time) - now;
                }
                const auto due = dueTime(front.job.time);
                const auto wait = std::chrono::duration_cast<std::chrono::milliseconds>(due - now).count();
                if (due > now && wait >= 1) {
                    m_timer.start(int(wait));
                    break;
                }
                if (m_dropping && m_ready.size() > 1 && dueTime(m_ready[1].job.time) <= now) {
                    ++m_dropped;
                    m_ready.pop_front();
                    continue;
                }
                // Too slow to catch up: go on from here
                const auto late = now - due;
                if (late > std::chrono::milliseconds(m_dropping ? 500 : 5))
                    m_clockStart += late;
                ++m_measured;
            }
            finished = m_playing && front.job.last;
            m_shown = std::move(front.shown);
            m_ready.pop_front();
            showed = true;
            m_rendererWake.notify_one();
            if (finished)
                break;
            if (m_playing && !m_ready.empty()) // the timer is needed for the next one
                continue;
            break;
        }
        dropped = m_dropped;
    }
    if (showed)
        emit frameShown();
    if (finished)
        pause();
    if (const double seconds = std::chrono::duration<double>(Clock::now() - m_measureStart).count(); m_playing && seconds >= 1) {
        emit measured(m_measured / seconds, dropped);
        m_measureStart = Clock::now();
        m_measured = 0;
    }
}
