// Tests of the window. XV_SCREENSHOTS=<directory> stores how it looks.

#include "Canvas.h"
#include "Dialogs.h"
#include "FormatBox.h"
#include "MainWindow.h"
#include "Panel.h"
#include "Theme.h"
#include "Timeline.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QElapsedTimer>
#include <QGroupBox>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSettings>
#include <QSignalSpy>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QToolButton>
#include <QtTest>

#include <cstring>

using namespace xv;

namespace {
// As in test_media.cpp
int numberIn(const XvPicture &p)
{
    int number = 0;
    for (int bit = 0; bit < 10 && p.width() >= 320; ++bit)
        number |= (p.sample(0, bit * 32 + 16, 16) > p.maxValue() / 2) << bit;
    return number;
}

// 50 frames per second, but reading one takes as long as two
class SlowSource final : public XvSource {
public:
    explicit SlowSource(XvEngine engine)
    {
        m_info.engine = engine;
        m_info.width = 64;
        m_info.height = 64;
        m_info.format = xvFindFormat("yuv420p");
        m_info.frameRate = {50, 1};
        m_info.frameCount = 1000;
    }
    XvPicture read(int64_t, std::string &) override
    {
        QThread::msleep(40);
        XvPicture p(64, 64, 8, 1, 1, true, false);
        for (int c = 0; c < 3; ++c)
            p.fill(c, 128);
        return p;
    }
    std::unique_ptr<XvSource> clone(std::string &) const override { return std::make_unique<SlowSource>(m_info.engine); }
};
} // namespace

class TestUi : public QObject {
    Q_OBJECT

    QString m_media;
    QTemporaryDir m_dir;

    void save(QWidget *widget, const char *name)
    {
        const QString directory = qEnvironmentVariable("XV_SCREENSHOTS");
        if (directory.isEmpty())
            return;
        QTest::qWait(60);
        widget->grab().save(QDir(directory).filePath(QString::fromLatin1(name) + QStringLiteral(".png")));
    }
    QString clip(const char *name) const { return QDir(m_media).filePath(QString::fromLatin1(name)); }
    // Until the picture belongs to the frame and to the present settings and view
    static bool waitFor(MainWindow &w, int frame)
    {
        return QTest::qWaitFor([&] { return w.player()->shown().frame == frame && w.player()->shown().source.isValid(); }, 5000);
    }
    static QSpinBox *frameBox(MainWindow &w)
    {
        for (QSpinBox *b : w.findChildren<QSpinBox *>())
            if (b->toolTip().startsWith(QStringLiteral("Number of the frame")))
                return b;
        return nullptr;
    }
    static QAction *action(MainWindow &w, const QString &text)
    {
        for (QAction *a : w.findChildren<QAction *>())
            if (a->text() == text)
                return a;
        return nullptr;
    }
    template <class T>
    static T *child(QWidget *parent, const QString &group, int index)
    {
        for (QGroupBox *g : parent->findChildren<QGroupBox *>())
            if (g->title() == group)
                return g->findChildren<T *>().value(index);
        return nullptr;
    }
    static void choose(QComboBox *box, const QString &text)
    {
        for (int i = 0; i < box->count(); ++i)
            if (box->itemText(i).startsWith(text)) {
                box->setCurrentIndex(i);
                emit box->activated(i);
                return;
            }
        QFAIL(qPrintable(QStringLiteral("no choice ") + text));
    }

private slots:
    void initTestCase()
    {
        QCoreApplication::setOrganizationName(QStringLiteral("XvTest"));
        QCoreApplication::setApplicationName(QStringLiteral("XvYuvEditorTest"));
        QStandardPaths::setTestModeEnabled(true);
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_dir.path());
        Theme::apply(*qApp);
        m_media = qEnvironmentVariable("XV_TEST_MEDIA");
    }

    void opening()
    {
        MainWindow w;
        w.show();
        QVERIFY(!w.isOpen());
        QVERIFY(w.focusWidget() == w.canvas()); // so that the keys for playing work at once
        save(&w, "empty");
        w.openPath(clip("h264_bframes.mp4"));
        QVERIFY(w.isOpen() && waitFor(w, 0));
        QVERIFY(w.focusWidget() == w.canvas());
        QVERIFY(w.windowTitle().startsWith(QStringLiteral("h264_bframes.mp4")));
        frameBox(w)->setValue(57);
        QVERIFY(waitFor(w, 57));
        QCOMPARE(numberIn(w.player()->shown().source), 57);
        QTest::keyClick(&w, Qt::Key_Left);
        QVERIFY(waitFor(w, 56));
        QTest::keyClick(&w, Qt::Key_End);
        QVERIFY(waitFor(w, 99));
        QTest::keyClick(&w, Qt::Key_Home);
        QVERIFY(waitFor(w, 0));
        QVERIFY(!w.player()->shown().image.isNull());
        save(&w, "media");
        // A raw file whose name says everything opens without a question
        const QString raw = m_dir.filePath(QStringLiteral("clip_320x192_25fps_p010le.yuv"));
        XvExportOptions o;
        o.path = raw.toStdString();
        o.last = 9;
        o.settings.format = xvFindFormat("p010le");
        QCOMPARE(w.exportTo(o), QString());
        w.openPath(raw);
        QVERIFY(waitFor(w, 0));
        QCOMPARE(w.player()->source()->info().format, xvFindFormat("p010le"));
        QCOMPARE(int(w.player()->source()->info().frameCount), 10);
    }

    // Frames come in order and in time; the range is repeated
    void playing()
    {
        MainWindow w;
        w.show();
        QVERIFY(w.openMedia(clip("h264_bframes.mp4")) && waitFor(w, 0));
        std::vector<int> frames;
        connect(w.player(), &Player::frameShown, &w, [&] {
            const ShownFrame &f = w.player()->shown();
            frames.push_back(int(f.frame));
            QCOMPARE(numberIn(f.source), int(f.frame));
        });
        QElapsedTimer clock;
        clock.start();
        w.player()->play();
        QVERIFY(w.player()->isPlaying());
        QVERIFY(QTest::qWaitFor([&] { return w.player()->shown().frame >= 25; }, 5000));
        const qint64 time = clock.elapsed();
        QVERIFY2(time > 850 && time < 1700, qPrintable(QString::number(time)));
        w.player()->pause();
        QVERIFY(std::is_sorted(frames.begin(), frames.end()));
        QVERIFY2(frames.size() > 15, qPrintable(QString::number(frames.size())));
        QTest::qWait(150);
        const qint64 stopped = w.player()->shown().frame;
        QTest::qWait(150);
        QCOMPARE(w.player()->shown().frame, stopped);
        QCOMPARE(qint64(frameBox(w)->value()), stopped);

        // To the end, then it stops by itself
        w.player()->seek(90);
        QVERIFY(waitFor(w, 90));
        frameBox(w)->setValue(90);
        w.player()->play();
        QVERIFY(QTest::qWaitFor([&] { return !w.player()->isPlaying(); }, 5000));
        QCOMPARE(int(w.player()->shown().frame), 99);

        // Repeating a range, every frame
        w.player()->setDropping(false);
        w.player()->setRange(10, 14);
        w.player()->setLoop(true);
        w.player()->setSpeed(4);
        w.player()->seek(10);
        QVERIFY(waitFor(w, 10));
        frames.clear();
        w.player()->play();
        QVERIFY(QTest::qWaitFor([&] { return frames.size() >= 13; }, 5000));
        w.player()->pause();
        for (size_t i = 0; i < 12; ++i)
            QCOMPARE(frames[i], 10 + int(i % 5));
    }

    // YUV files of every kind of storage: every frame, in order, with the right picture
    void playingRaw()
    {
        MainWindow w;
        w.show();
        w.player()->setDropping(false);
        for (const char *format : {"yuv420p", "nv12", "yuv420p10le", "p010le", "yuyv422", "v210", "gray", "nv15", "nv12_64z32", "mt2110t", "m420", "x0l2"}) {
            QVERIFY(w.openMedia(clip("h264_bframes.mp4")) && waitFor(w, 0));
            XvExportOptions o;
            o.path = m_dir.filePath(QStringLiteral("play_320x192_25fps_%1.yuv").arg(QLatin1String(format))).toStdString();
            o.last = 14;
            o.settings.format = xvFindFormat(format);
            QCOMPARE(w.exportTo(o), QString());
            w.openPath(QString::fromStdString(o.path)); // the name says the size and the format
            QVERIFY(waitFor(w, 0) && w.player()->source()->info().engine == XvEngine::Raw);
            QCOMPARE(w.player()->source()->info().format->id, std::string(format));
            std::vector<int> frames;
            bool right = true;
            const auto connection = connect(w.player(), &Player::frameShown, &w, [&] {
                const ShownFrame &f = w.player()->shown();
                right &= !f.image.isNull() && numberIn(f.source) == int(f.frame);
                if (frames.empty() || frames.back() != int(f.frame)) // the last one is drawn again at the end
                    frames.push_back(int(f.frame));
            });
            QElapsedTimer clock;
            clock.start();
            w.player()->play();
            QVERIFY(QTest::qWaitFor([&] { return !w.player()->isPlaying(); }, 10000));
            QVERIFY2(clock.elapsed() >= 14 * 40, format); // not faster than the frame rate
            disconnect(connection);
            QVERIFY2(right && frames.size() == 15 && frames.front() == 0 && frames.back() == 14 && std::is_sorted(frames.begin(), frames.end()), format);
        }
    }

    // A slow file: as many frames as possible are shown, 25 per second here, and not only a few
    void playingSlow()
    {
        for (const XvEngine engine : {XvEngine::Raw, XvEngine::FFmpeg}) {
            Player player;
            player.setSource(std::make_shared<SlowSource>(engine));
            player.setView({ViewMode::Result, 0.5, {0, 0, 64, 64}, {64, 64}, {}});
            std::vector<int> frames;
            connect(&player, &Player::frameShown, &player, [&] { frames.push_back(int(player.shown().frame)); });
            player.play();
            QVERIFY(QTest::qWaitFor([&] { return !frames.empty(); }, 3000));
            QTest::qWait(1500);
            const size_t count = frames.size();
            const int last = frames.back();
            player.pause();
            QVERIFY(std::is_sorted(frames.begin(), frames.end()));
            QVERIFY2(count >= 20, qPrintable(QString::number(count)));
            if (engine == XvEngine::Raw) // stays in time by not reading every frame; a decoder has to
                QVERIFY2(last >= 60, qPrintable(QString::number(last)));
        }
    }

    // HDR to SDR: while playing only for what the window shows, afterwards completely
    void playingHdr()
    {
        MainWindow w;
        w.show();
        QVERIFY(w.openMedia(clip("hdr10.mkv")) && waitFor(w, 0));
        w.player()->setLoop(true);
        choose(child<QComboBox>(w.panel(), QStringLiteral("Colour, SDR and HDR"), 0), QStringLiteral("SDR  BT.709"));
        const auto shown = [&]() -> const ShownFrame & { return w.player()->shown(); };
        const auto complete = [&] { return !shown().reduced && shown().result.width() == 320 && shown().whole == QSize(320, 192) && shown().area.width == 320; };
        const auto isSdr = [&] { return shown().result.isValid() && shown().result.color.transfer == XvTransfer::BT709; };
        QVERIFY(QTest::qWaitFor([&] { return isSdr() && complete(); }, 3000));

        w.canvas()->setZoom(0.5);
        w.player()->play();
        QVERIFY(QTest::qWaitFor([&] { return shown().reduced; }, 5000));
        QVERIFY(isSdr() && shown().result.width() == 160 && shown().whole == QSize(320, 192) && !shown().inResult(10, 10));
        QCOMPARE(shown().image.size(), QSize(160, 96));
        w.player()->pause();
        QVERIFY(QTest::qWaitFor(complete, 5000));
        QCOMPARE(numberIn(shown().result), int(shown().frame));

        // Enlarged: a part, but with the same values
        w.canvas()->setZoom(16);
        w.player()->play();
        QVERIFY(QTest::qWaitFor([&] { return shown().area.width < 320 && shown().result.isValid(); }, 5000));
        w.player()->pause();
        const ShownFrame part = shown();
        QVERIFY(!part.reduced && part.area.width < 320 && part.whole == QSize(320, 192));
        QVERIFY(QTest::qWaitFor(complete, 5000));
        QCOMPARE(shown().frame, part.frame);
        const XvRectF &v = part.view.part;
        for (int y = int(v.y); y < int(v.y + v.height); ++y)
            for (int x = int(v.x); x < int(v.x + v.width); ++x) {
                const auto at = part.inResult(x, y);
                QVERIFY(at);
                for (int c = 0; c < 3; ++c)
                    QCOMPARE(part.result.sample(c, at->x(), at->y()), shown().result.sample(c, x, y));
            }

        // The result is not needed while only the source is shown, but it is there afterwards
        w.canvas()->setZoom(0);
        action(w, QStringLiteral("Source"))->trigger();
        w.player()->play();
        QVERIFY(QTest::qWaitFor([&] { return !shown().result.isValid() && !shown().image.isNull(); }, 5000));
        action(w, QStringLiteral("Split"))->trigger();
        QVERIFY(QTest::qWaitFor([&] { return isSdr() && shown().view.mode == ViewMode::Split; }, 5000));
        action(w, QStringLiteral("Source"))->trigger();
        w.player()->pause();
        QVERIFY(QTest::qWaitFor([&] { return isSdr() && complete(); }, 5000));
    }

    void editing()
    {
        MainWindow w;
        w.show();
        QVERIFY(w.openMedia(clip("h264_bframes.mp4")) && waitFor(w, 0));
        Panel *panel = w.panel();
        const auto result = [&]() -> const XvPicture & { return w.player()->shown().result; };

        // Bit depth with the buttons
        for (QToolButton *b : panel->findChildren<QToolButton *>())
            if (b->text() == QStringLiteral("10"))
                b->click();
        QCOMPARE(QString::fromStdString(panel->outputFormat()->id), QStringLiteral("yuv420p10le"));
        QVERIFY(QTest::qWaitFor([&] { return result().depth() == 10; }, 3000));

        // Format by typing an alias
        auto *format = panel->findChild<FormatBox *>();
        format->setFocus();
        format->lineEdit()->setText(QStringLiteral("YUY2"));
        QTest::keyClick(format->lineEdit(), Qt::Key_Return);
        QCOMPARE(QString::fromStdString(panel->outputFormat()->id), QStringLiteral("yuyv422"));
        QVERIFY(QTest::qWaitFor([&] { return result().depth() == 8 && result().log2ChromaH() == 0; }, 3000));
        // This name also says that the range is full
        format->setFocus();
        format->lineEdit()->setText(QStringLiteral("yuvj422p"));
        QTest::keyClick(format->lineEdit(), Qt::Key_Return);
        QCOMPARE(QString::fromStdString(panel->outputFormat()->id), QStringLiteral("yuv422p"));
        QVERIFY(panel->settings().color.range == XvRange::Full);
        QVERIFY(QTest::qWaitFor([&] { return result().color.range == XvRange::Full; }, 3000));
        // The keyboard belongs to the picture again: Space plays
        QVERIFY(QTest::qWaitFor([&] { return w.canvas()->hasFocus(); }, 1000));
        QTest::keyClick(w.canvas(), Qt::Key_Space);
        QVERIFY(w.player()->isPlaying());
        QTest::keyClick(w.canvas(), Qt::Key_Space);
        QVERIFY(!w.player()->isPlaying());

        // Crop: shows the source with a rectangle
        for (QGroupBox *g : panel->findChildren<QGroupBox *>())
            if (g->title() == QStringLiteral("Crop"))
                g->setChecked(true);
        QCOMPARE(w.canvas()->mode(), ViewMode::Source);
        child<QSpinBox>(panel, QStringLiteral("Crop"), 0)->setValue(40);
        child<QSpinBox>(panel, QStringLiteral("Crop"), 1)->setValue(20);
        child<QSpinBox>(panel, QStringLiteral("Crop"), 2)->setValue(200);
        child<QSpinBox>(panel, QStringLiteral("Crop"), 3)->setValue(100);
        QVERIFY(QTest::qWaitFor([&] { return result().width() == 200 && result().height() == 100; }, 3000));
        save(&w, "crop");
        // Moved with the mouse, to even positions because of the chroma planes
        const QPoint middle = w.canvas()->rect().center();
        QTest::mousePress(w.canvas(), Qt::LeftButton, {}, middle);
        QTest::mouseMove(w.canvas(), middle + QPoint(31, 17));
        QTest::mouseRelease(w.canvas(), Qt::LeftButton, {}, middle + QPoint(31, 17));
        const XvRect moved = panel->settings().crop;
        QVERIFY2(moved.x > 40 && moved.y > 20 && moved.x % 2 == 0 && moved.y % 2 == 0 && moved.width == 200 && moved.height == 100,
                 qPrintable(QStringLiteral("%1 %2 %3 %4").arg(moved.x).arg(moved.y).arg(moved.width).arg(moved.height)));

        // Scale keeps the aspect ratio of the crop
        for (QGroupBox *g : panel->findChildren<QGroupBox *>())
            if (g->title() == QStringLiteral("Scale"))
                g->setChecked(true);
        child<QSpinBox>(panel, QStringLiteral("Scale"), 0)->setValue(640);
        QCOMPARE(panel->settings().height, 320);
        QVERIFY(QTest::qWaitFor([&] { return result().width() == 640 && result().height() == 320; }, 3000));

        // SDR to HDR
        choose(child<QComboBox>(panel, QStringLiteral("Colour, SDR and HDR"), 0), QStringLiteral("HDR10"));
        QVERIFY(QTest::qWaitFor([&] { return result().color.transfer == XvTransfer::PQ; }, 3000));
        action(w, QStringLiteral("Result"))->trigger();
        save(&w, "edited");
        panel->reset();
        QVERIFY(QTest::qWaitFor([&] { return result().width() == 320 && !result().color.isHdr(); }, 3000));
        XvProcessSettings nothing;
        nothing.format = panel->outputFormat();
        QVERIFY(panel->settings() == nothing);
    }

    void cropAndScale()
    {
        MainWindow w;
        w.show();
        QVERIFY(w.openMedia(clip("h264_bframes.mp4")) && waitFor(w, 0)); // 320 x 192, 4:2:0
        Panel *panel = w.panel();
        const auto group = [&](const char *title) {
            for (QGroupBox *g : panel->findChildren<QGroupBox *>())
                if (g->title() == QLatin1String(title))
                    return g;
            return static_cast<QGroupBox *>(nullptr);
        };
        const auto crop = [&] { return panel->settings().crop; };
        const auto size = [&] { return QSize(panel->settings().width, panel->settings().height); };
        const auto shows = [&](int width, int height) {
            return QTest::qWaitFor([&] { return w.player()->shown().result.width() == width && w.player()->shown().result.height() == height; }, 3000);
        };
        QComboBox *aspect = child<QComboBox>(panel, QStringLiteral("Crop"), 0), *preset = child<QComboBox>(panel, QStringLiteral("Scale"), 0);
        auto *keep = group("Scale")->findChild<QCheckBox *>();

        // The largest rectangle with this aspect ratio, in the middle, on even positions
        group("Crop")->setChecked(true);
        choose(aspect, QStringLiteral("1:1"));
        QVERIFY((crop() == XvRect{64, 0, 192, 192}) && shows(192, 192));
        choose(aspect, QStringLiteral("16:9"));
        QVERIFY(crop() == (XvRect{0, 6, 320, 180}));

        // With the mouse: a corner, an edge, and beyond the picture
        w.canvas()->setZoom(1);
        const QPoint origin(qRound((w.canvas()->width() - 320) / 2.0), qRound((w.canvas()->height() - 192) / 2.0));
        const auto drag = [&](QPoint from, QPoint to) {
            QTest::mousePress(w.canvas(), Qt::LeftButton, {}, origin + from);
            QTest::mouseMove(w.canvas(), origin + (from + to) / 2);
            QTest::mouseMove(w.canvas(), origin + to);
            QTest::mouseRelease(w.canvas(), Qt::LeftButton, {}, origin + to);
        };
        drag({0, 6}, {41, 27});
        QVERIFY(crop() == (XvRect{42, 28, 278, 158}));
        const XvRect before = crop();
        drag({320, 100}, {250, 100});
        QVERIFY(crop() == (XvRect{before.x, before.y, 250 - before.x, before.height}));
        drag({150, 186}, {150, 500});
        QCOMPARE(crop().y + crop().height, 192);
        QVERIFY(shows(crop().width, crop().height));

        // Scaling begins with the size of the crop, and follows it afterwards
        const auto isTrue = [&] { return std::abs(double(size().width()) / size().height() - double(crop().width) / crop().height) < 0.02; };
        group("Scale")->setChecked(true);
        QCOMPARE(size(), QSize(crop().width, crop().height));
        child<QSpinBox>(panel, QStringLiteral("Scale"), 0)->setValue(800);
        QVERIFY(isTrue() && size().width() == 800);
        choose(aspect, QStringLiteral("1:1"));
        QCOMPARE(size(), QSize(800, 800));
        QVERIFY(shows(800, 800));
        choose(aspect, QStringLiteral("4:3"));
        QVERIFY(isTrue() && size().width() == 800);
        child<QSpinBox>(panel, QStringLiteral("Scale"), 1)->setValue(300);
        QVERIFY(isTrue() && size().height() == 300);
        child<QSpinBox>(panel, QStringLiteral("Crop"), 2)->setValue(100);
        QVERIFY(isTrue());
        drag({int(crop().x) + 100, 100}, {int(crop().x) + 160, 100});
        QVERIFY(crop().width == 160 && isTrue());

        // Presets
        choose(aspect, QStringLiteral("16:9"));
        choose(preset, QStringLiteral("50 %"));
        QCOMPARE(size(), QSize(160, 90));
        choose(preset, QStringLiteral("Full HD"));
        QCOMPARE(size(), QSize(1920, 1080));
        choose(aspect, QStringLiteral("1:1"));
        choose(preset, QStringLiteral("Full HD")); // fits into it
        QCOMPARE(size(), QSize(1080, 1080));
        keep->setChecked(false);
        choose(preset, QStringLiteral("CIF")); // exactly, stretched because the user wants it
        QCOMPARE(size(), QSize(352, 288));
        choose(aspect, QStringLiteral("16:9"));
        QCOMPARE(size(), QSize(352, 288));
        QVERIFY(shows(352, 288));
        keep->setChecked(true);
        QCOMPARE(size(), QSize(352, 198));

        // Without the crop, and without scaling
        group("Crop")->setChecked(false);
        QVERIFY(crop().isEmpty());
        QCOMPARE(size(), QSize(352, 212)); // 320 x 192 again
        group("Scale")->setChecked(false);
        QVERIFY(shows(320, 192) && w.player()->shown().result.depth() == 8);
    }

    void views()
    {
        MainWindow w;
        w.show();
        QVERIFY(w.openMedia(clip("hdr10.mkv")) && waitFor(w, 0));
        Panel *panel = w.panel();
        choose(child<QComboBox>(panel, QStringLiteral("Colour, SDR and HDR"), 0), QStringLiteral("SDR  BT.709"));
        QVERIFY(QTest::qWaitFor([&] { return w.player()->shown().result.color.transfer == XvTransfer::BT709; }, 3000));
        action(w, QStringLiteral("Split"))->trigger();
        QVERIFY(QTest::qWaitFor([&] { return w.player()->shown().view.mode == ViewMode::Split; }, 3000));
        save(&w, "split_hdr");
        action(w, QStringLiteral("Source"))->trigger();
        for (const QString &channel : {QStringLiteral("Y"), QStringLiteral("U"), QStringLiteral("Colour")}) {
            action(w, channel)->trigger();
            QVERIFY(QTest::qWaitFor([&] { return w.player()->shown().view.render == w.canvas()->render(); }, 3000));
        }
        // The pixel under the mouse stays there while zooming
        const QPointF at(w.canvas()->width() * 0.3, w.canvas()->height() * 0.4);
        QSignalSpy hovered(w.canvas(), &Canvas::hovered);
        QTest::mouseMove(w.canvas(), at.toPoint());
        QVERIFY(!hovered.isEmpty());
        const QPoint before = hovered.last().at(0).toPoint();
        for (int i = 0; i < 6; ++i) {
            QWheelEvent wheel(at, w.canvas()->mapToGlobal(at), {}, {0, 120}, Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
            QApplication::sendEvent(w.canvas(), &wheel);
        }
        QTest::mouseMove(w.canvas(), at.toPoint() + QPoint(1, 0));
        const QPoint after = hovered.last().at(0).toPoint();
        QVERIFY2((before - after).manhattanLength() <= 1, qPrintable(QStringLiteral("%1,%2 -> %3,%4").arg(before.x()).arg(before.y()).arg(after.x()).arg(after.y())));
        action(w, QStringLiteral("Values of the pixels"))->trigger();
        QVERIFY(w.canvas()->zoom() >= 44);
        QVERIFY(QTest::qWaitFor([&] { return std::fabs(w.player()->shown().view.pixels.width() / w.player()->shown().view.part.width - w.canvas()->zoom()) < 0.01; }, 3000));
        save(&w, "values");
    }

    void exporting()
    {
        MainWindow w;
        w.show();
        QVERIFY(w.openMedia(clip("h264_bframes.mp4")) && waitFor(w, 0));
        frameBox(w)->setValue(20);
        action(w, QStringLiteral("Mark &start of the range"))->trigger();
        frameBox(w)->setValue(34);
        action(w, QStringLiteral("Mark &end of the range"))->trigger();
        ExportDialog dialog(w.player()->source()->info(), w.panel()->settings(), {}, 34, 20, 34, m_dir.path(), &w);
        dialog.show();
        XvExportOptions o = dialog.options();
        QCOMPARE(int(o.first), 20);
        QCOMPARE(int(o.last), 34);
        const auto format = dialog.findChild<FormatBox *>();
        format->setFormat(xvFindFormat("v210"));
        emit format->formatChanged();
        o = dialog.options();
        QVERIFY2(QString::fromStdString(o.path).endsWith(QStringLiteral("h264_bframes_frames20-34_320x192_25fps_v210.yuv")), o.path.c_str());
        save(&dialog, "export");
        // Y4M cannot store packed formats
        for (QComboBox *box : dialog.findChildren<QComboBox *>())
            if (box != format)
                choose(box, QStringLiteral("Y4M"));
        for (QPushButton *b : dialog.findChildren<QPushButton *>())
            if (b->text() == QStringLiteral("Export"))
                QVERIFY(!b->isEnabled());
        dialog.close();

        QCOMPARE(w.exportTo(o), QString());
        w.openPath(QString::fromStdString(o.path));
        QVERIFY(waitFor(w, 0));
        QCOMPARE(int(w.player()->source()->info().frameCount), 15);
        QCOMPARE(numberIn(w.player()->shown().source), 20);
        o.first = 0;
        o.last = 0;
        QVERIFY(!w.exportTo(o).isEmpty()); // would replace the open file
    }

    // Every control for bit depth, format and colours, and what is in the exported file then
    void converting()
    {
        const QString colour = QStringLiteral("Colour, SDR and HDR"), format = QStringLiteral("Bit depth and format"), source = QStringLiteral("Source");
        const auto bits = [=](Panel *p, const char *text) {
            for (QToolButton *b : p->findChildren<QToolButton *>())
                if (b->text() == QLatin1String(text))
                    b->click();
        };
        const auto pick = [](Panel *p, const QString &group, int box, const char *text) { choose(child<QComboBox>(p, group, box), QLatin1String(text)); };
        const auto nits = [=](Panel *p, int box, double value) { child<QDoubleSpinBox>(p, colour, box)->setValue(value); };
        enum { Convert, Range, Transfer, Primaries, Matrix, Curve };
        enum { Peak, White, Highlights };
        struct Case {
            const char *clip, *format;
            std::function<void(Panel *)> set;
            std::function<void(XvProcessSettings &, XvColorInfo &)> expected; // the settings, and the colours of the source
        };
        const XvColorInfo pq = xvColorHdr10(), hlg = xvColorHlg(), sdr = xvColorSdr709();
        const char *film = "h264_bframes.mp4", *hdr = "hdr10.mkv"; // BT.601 because of its size; PQ with a peak of 1200 nits
        const Case cases[] = {
            {film, "yuv420p10le", [=](Panel *p) { bits(p, "10"); }, {}},
            {film, "yuv420p12le", [=](Panel *p) { bits(p, "12"); }, {}},
            {film, "yuv420p16le", [=](Panel *p) { bits(p, "16"); }, {}},
            {hdr, "yuv420p", [=](Panel *p) { bits(p, "8 bit"); }, {}}, // only fewer bits, still HDR
            {hdr, "yuv420p12le", [=](Panel *p) { bits(p, "12"); }, {}},
            {hdr, "yuv420p", [=](Panel *p) { bits(p, "8 bit"); pick(p, format, 1, "Error"); }, [](auto &s, auto &) { s.rounding = XvRounding::ErrorDiffusion; }},
            {hdr, "yuv420p", [=](Panel *p) { bits(p, "8 bit"); pick(p, format, 1, "Ordered"); }, [](auto &s, auto &) { s.rounding = XvRounding::Ordered; }},
            {hdr, "p012le", [=](Panel *p) { p->setOutputFormat(xvFindFormat("nv12")); bits(p, "12"); }, {}},
            // HDR to SDR with everything that can be set
            {hdr, "yuv420p", [=](Panel *p) { pick(p, colour, Convert, "SDR  BT.709"); bits(p, "8 bit"); }, [=](auto &s, auto &) { s.color = sdr; }},
            {hdr, "nv12", [=](Panel *p) { pick(p, colour, Convert, "SDR  BT.709"); p->setOutputFormat(xvFindFormat("nv12")); pick(p, colour, Curve, "Hable"); nits(p, Peak, 2000); nits(p, White, 120); },
             [=](auto &s, auto &) { s.color = sdr; s.tone = {XvToneCurve::Hable, 2000, 120, 0}; }},
            {hdr, "yuv420p10le", [=](Panel *p) { pick(p, colour, Convert, "SDR  BT.2020"); pick(p, colour, Curve, "Mobius"); }, [](auto &s, auto &) { s.color = xvColorSdr2020(); s.tone.curve = XvToneCurve::Mobius; }},
            {hdr, "yuv422p", [=](Panel *p) { pick(p, colour, Convert, "SDR  BT.601"); p->setOutputFormat(xvFindFormat("yuv422p")); pick(p, colour, Curve, "Reinhard"); },
             [](auto &s, auto &) { s.color = xvColorSdr601(false); s.tone.curve = XvToneCurve::Reinhard; }},
            {hdr, "yuv420p10le", [=](Panel *p) { pick(p, colour, Convert, "HDR  HLG"); }, [=](auto &s, auto &) { s.color = hlg; }},
            // SDR to HDR
            {film, "p010le", [=](Panel *p) { pick(p, colour, Convert, "HDR10"); p->setOutputFormat(xvFindFormat("p010le")); }, [=](auto &s, auto &) { s.color = pq; }},
            {film, "yuv420p10le", [=](Panel *p) { pick(p, colour, Convert, "HDR10"); bits(p, "10"); nits(p, White, 100); nits(p, Highlights, 1000); },
             [=](auto &s, auto &) { s.color = pq; s.tone.sdrWhite = 100; s.tone.expandedPeak = 1000; }},
            {film, "yuv420p10le", [=](Panel *p) { pick(p, colour, Convert, "HDR  HLG"); bits(p, "10"); }, [=](auto &s, auto &) { s.color = hlg; }},
            // Between SDR standards, ranges, and one by one
            {film, "yuv420p", [=](Panel *p) { pick(p, colour, Convert, "SDR  BT.709"); }, [=](auto &s, auto &) { s.color = sdr; }},
            {film, "yuv420p", [=](Panel *p) { pick(p, colour, Range, "Full"); }, [](auto &s, auto &) { s.color.range = XvRange::Full; }},
            {film, "yuv444p12le", [=](Panel *p) { pick(p, colour, Convert, "Custom"); pick(p, colour, Transfer, "sRGB"); pick(p, colour, Primaries, "Display P3"); pick(p, colour, Matrix, "BT.709");
                                                  p->setOutputFormat(xvFindFormat("yuv444p12le")); },
             [](auto &s, auto &) { s.color.transfer = XvTransfer::SRGB; s.color.primaries = XvPrimaries::DisplayP3; s.color.matrix = XvMatrix::BT709; }},
            // A file that does not say what it is: set by hand
            {film, "yuv420p", [=](Panel *p) { pick(p, source, 0, "HDR PQ"); pick(p, source, 1, "BT.2020"); pick(p, source, 2, "BT.2020"); pick(p, colour, Convert, "SDR  BT.709"); },
             [=](auto &s, auto &from) { from = xvOverrideColor(from, pq); s.color = sdr; }},
        };
        int number = 0;
        for (const Case &c : cases) {
            const QByteArray name = QByteArray(c.clip) + " -> " + c.format + ", case " + QByteArray::number(number++);
            MainWindow w;
            w.show();
            QVERIFY(w.openMedia(clip(c.clip)) && waitFor(w, 0));
            c.set(w.panel());
            const XvSourceInfo info = w.player()->source()->info();
            XvProcessSettings expected;
            XvColorInfo from = info.color;
            if (c.expected)
                c.expected(expected, from);
            expected.format = xvFindFormat(c.format);
            QVERIFY2(w.panel()->outputFormat() == expected.format, name + ": " + w.panel()->outputFormat()->id.c_str());

            ExportDialog dialog(info, w.panel()->settings(), xvOverrideColor(info.color, w.panel()->tags()), 0, 0, 2, m_dir.path(), &w);
            const XvExportOptions o = dialog.options();
            QCOMPARE(w.exportTo(o), QString());
            const XvRawGuess guess = xvGuessRaw(o.path); // the name is all that a YUV file says about itself
            QVERIFY2(guess.formatKnown && guess.sizeKnown && guess.options.format == expected.format, o.path.c_str());
            const XvColorInfo out = xvDescribeOutput(info.width, info.height, from, expected).color, back = xvResolveColor(guess.options.color, info.width, info.height);
            QVERIFY2(back.transfer == out.transfer && back.matrix == out.matrix && back.range == out.range && back.primaries == out.primaries,
                     name + ": " + o.path.c_str() + " is " + xvDescribe(back).c_str() + ", not " + xvDescribe(out).c_str());
            std::string error;
            const auto file = xvOpenRaw(o.path, guess.options, error), original = xvOpenFFmpeg(clip(c.clip).toStdString(), {}, error);
            QVERIFY(file && original && file->info().frameCount == 3);
            const XvProcessor processor(expected);
            for (int i = 0; i < 3; ++i) {
                XvPicture picture = original->read(i, error);
                picture.color = from;
                const XvPicture got = file->read(i, error), want = processor.process(picture);
                for (int plane = 0; plane < 3; ++plane)
                    for (int y = 0; y < want.planeHeight(plane); ++y)
                        QVERIFY2(!std::memcmp(got.row(plane, y), want.row(plane, y), size_t(want.planeWidth(plane)) * 2), name);
            }
            QVERIFY2(QTest::qWaitFor([&] {
                const XvPicture &p = w.player()->shown().result;
                return p.isValid() && p.depth() == expected.format->depth && p.color.transfer == out.transfer && p.color.matrix == out.matrix;
            }, 5000), name);
            QFile::remove(QString::fromStdString(o.path));
        }
    }

    // The whole way as with the mouse: crop, scale and a range, File > Export, and what is in the file
    void exportingEdited()
    {
        MainWindow w;
        w.show();
        QVERIFY(w.openMedia(clip("h264_bframes.mp4")) && waitFor(w, 0));
        Panel *panel = w.panel();
        for (const char *title : {"Crop", "Scale"})
            for (QGroupBox *g : panel->findChildren<QGroupBox *>())
                if (g->title() == QLatin1String(title))
                    g->setChecked(true);
        child<QSpinBox>(panel, QStringLiteral("Crop"), 0)->setValue(40);
        child<QSpinBox>(panel, QStringLiteral("Crop"), 1)->setValue(20);
        child<QSpinBox>(panel, QStringLiteral("Crop"), 2)->setValue(200);
        child<QSpinBox>(panel, QStringLiteral("Crop"), 3)->setValue(100);
        child<QSpinBox>(panel, QStringLiteral("Scale"), 0)->setValue(300);
        frameBox(w)->setValue(20);
        action(w, QStringLiteral("Mark &start of the range"))->trigger();
        frameBox(w)->setValue(34);
        action(w, QStringLiteral("Mark &end of the range"))->trigger();
        frameBox(w)->setValue(27);

        XvProcessSettings expected;
        expected.crop = {40, 20, 200, 100};
        expected.width = 300;
        expected.height = 150;
        std::string error;
        const auto original = xvOpenFFmpeg(clip("h264_bframes.mp4").toStdString(), {}, error);
        QVERIFY(original);
        struct Case {
            const char *kind, *format, *frames, *file;
            int first, last;
        };
        for (const Case &c : {Case{"One file with", "nv12", "Marked range", "edited.yuv", 20, 34}, {"Y4M", "yuv422p10le", "All", "edited.y4m", 0, 99},
                              {"One file per frame", "yuyv422", "Marked range", "edited.yuv", 20, 34}, {"One file per frame", "nv16", "Marked range", "edited.yuv", 20, 34},
                              {"One file with", "yuv420p", "Current frame", "frame.yuv", 27, 27}}) {
            // What a user does in the windows that appear
            QStringList windows;
            QTimer user;
            connect(&user, &QTimer::timeout, &w, [&] {
                QWidget *top = QApplication::activeModalWidget();
                if (auto *dialog = qobject_cast<ExportDialog *>(top)) {
                    windows << QStringLiteral("export");
                    const auto click = [&](const char *text) {
                        for (QPushButton *b : dialog->findChildren<QPushButton *>())
                            if (b->text() == QLatin1String(text) && b->isEnabled())
                                b->click();
                    };
                    click(c.frames);
                    for (QComboBox *box : dialog->findChildren<QComboBox *>())
                        if (auto *format = qobject_cast<FormatBox *>(box)) {
                            format->setFormat(xvFindFormat(c.format));
                            emit format->formatChanged();
                        } else {
                            choose(box, QLatin1String(c.kind));
                        }
                    for (QLineEdit *line : dialog->findChildren<QLineEdit *>())
                        if (!qobject_cast<QAbstractSpinBox *>(line->parent()) && !qobject_cast<QComboBox *>(line->parent()))
                            line->setText(m_dir.filePath(QLatin1String(c.file)));
                    save(dialog, "export_edited");
                    // Not from here: this timer has to answer the question that may follow
                    for (QPushButton *b : dialog->findChildren<QPushButton *>())
                        if (b->text() == QStringLiteral("Export"))
                            QTimer::singleShot(0, b, &QPushButton::click);
                } else if (auto *box = qobject_cast<QMessageBox *>(top)) {
                    windows << box->text();
                    box->button(box->standardButtons() & QMessageBox::Yes ? QMessageBox::Yes : QMessageBox::Ok)->click();
                }
            });
            user.start(50);
            action(w, QStringLiteral("&Export..."))->trigger();
            user.stop();
            QCOMPARE(windows.value(windows.size() - 1), QStringLiteral("The export is finished."));
            // The second time the files are there already
            QCOMPARE(windows.contains(QStringLiteral("15 of the files exist already, for example edited_000020.yuv. Replace them?")), QLatin1String(c.format) == QLatin1String("nv16"));
            QCOMPARE(int(windows.size()), QLatin1String(c.format) == QLatin1String("nv16") ? 3 : 2);

            // The files hold exactly the edited frames
            expected.format = xvFindFormat(c.format);
            const XvProcessor processor(expected);
            const std::string path = m_dir.filePath(QLatin1String(c.file)).toStdString();
            const bool y4m = QLatin1String(c.kind) == QLatin1String("Y4M"), single = QLatin1String(c.kind) != QLatin1String("One file per frame");
            XvRawOptions raw;
            raw.format = expected.format;
            raw.width = 300;
            raw.height = 150;
            std::unique_ptr<XvSource> file;
            for (int i = c.first; i <= c.last; ++i) {
                if (!file || !single)
                    file = y4m ? xvOpenFFmpeg(path, {}, error) : xvOpenRaw(single ? path : xvFramePath(path, i), raw, error);
                QVERIFY2(file, error.c_str());
                QCOMPARE(int(file->info().frameCount), single ? c.last - c.first + 1 : 1);
                const XvPicture got = file->read(single ? i - c.first : 0, error), want = processor.process(original->read(i, error));
                QVERIFY(got.isValid() && got.width() == want.width() && got.height() == want.height() && got.depth() == want.depth());
                for (int plane = 0; plane < 3; ++plane)
                    for (int y = 0; y < want.planeHeight(plane); ++y)
                        QVERIFY2(!std::memcmp(got.row(plane, y), want.row(plane, y), size_t(want.planeWidth(plane)) * 2),
                                 qPrintable(QStringLiteral("%1 frame %2 plane %3 row %4").arg(QLatin1String(c.format)).arg(i).arg(plane).arg(y)));
            }
            // And the window shows the same picture
            QVERIFY(QTest::qWaitFor([&] {
                const ShownFrame &f = w.player()->shown();
                return f.frame == 27 && f.result.width() == 300 && f.result.depth() == expected.format->depth && f.result.log2ChromaH() == expected.format->log2ChromaH;
            }, 5000));
            const XvPicture want = processor.process(original->read(27, error));
            for (int y = 0; y < want.height(); ++y)
                QVERIFY(!std::memcmp(w.player()->shown().result.row(0, y), want.row(0, y), size_t(want.width()) * 2));
        }
    }

    void dialogs()
    {
        const QString path = m_dir.filePath(QStringLiteral("unknown.yuv"));
        {
            MainWindow w;
            QVERIFY(w.openMedia(clip("h264_bframes.mp4")));
            XvExportOptions o;
            o.path = path.toStdString();
            o.last = 4;
            o.settings.format = xvFindFormat("yuv420p");
            QCOMPARE(w.exportTo(o), QString());
        }
        XvRawOptions raw = xvGuessRaw(path.toStdString()).options;
        raw.width = 320;
        raw.height = 192;
        RawDialog dialog(path, raw);
        dialog.show();
        save(&dialog, "raw");
        QCOMPARE(dialog.options().width, 320);
        auto *format = dialog.findChild<FormatBox *>();
        dialog.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&dialog));
        format->setFocus();
        format->lineEdit()->setText(QStringLiteral("yuvj420p"));
        QTest::keyClick(format->lineEdit(), Qt::Key_Tab);
        QVERIFY(dialog.options().format->id == "yuv420p" && dialog.options().color.range == XvRange::Full);
        format->setFormat(xvFindFormat("m420"));
        QVERIFY(dialog.options().format->id == "m420" && dialog.options().color.range == XvRange::Unknown);
        dialog.findChildren<QSpinBox *>().first()->setValue(20000); // larger than the file
        for (QPushButton *b : dialog.findChildren<QPushButton *>())
            if (b->text().contains(QStringLiteral("Open")))
                QVERIFY(!b->isEnabled());
        VlcDialog vlc;
        vlc.show();
        save(&vlc, "vlc");
        QCOMPARE(vlc.options().speed, 1.0);
        // A long task has a window, whose button cancels it
        bool canceled = false;
        QTimer::singleShot(700, qApp, [] {
            for (QWidget *top : QApplication::topLevelWidgets())
                for (QPushButton *b : top->findChildren<QPushButton *>())
                    if (top->isVisible() && b->text() == QStringLiteral("Cancel") && top->windowTitle() == QStringLiteral("Test"))
                        b->click();
        });
        runTask(nullptr, QStringLiteral("Test"), {}, [&](const XvProgressFunction &progress) {
            for (int i = 0; i < 400 && !canceled; ++i) {
                canceled = progress({"Working", i / 400.0, i}) == XvContinue::Cancel;
                QThread::msleep(10);
            }
        });
        QVERIFY(canceled);
    }
};

QTEST_MAIN(TestUi)
#include "test_ui.moc"
