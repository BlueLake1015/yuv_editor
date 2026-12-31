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
#include <QPushButton>
#include <QSettings>
#include <QSignalSpy>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QToolButton>
#include <QtTest>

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
