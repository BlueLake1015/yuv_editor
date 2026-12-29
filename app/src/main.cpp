#include "MainWindow.h"
#include "Theme.h"

#include <QApplication>
#include <QCommandLineParser>
#include <QDir>
#include <QFileInfo>
#include <QTimer>

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    QApplication::setOrganizationName(QStringLiteral("Xv"));
    QApplication::setApplicationName(QStringLiteral("XvYuvEditor"));
    QApplication::setApplicationVersion(QStringLiteral(XV_VERSION));
    QApplication::setDesktopFileName(QStringLiteral("xvyuveditor"));
    Theme::apply(app);
    app.setWindowIcon(appIcon());

    QCommandLineParser parser;
    parser.setApplicationDescription(QObject::tr("Plays, converts and exports YUV video."));
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addPositionalArgument(QStringLiteral("file"), QObject::tr("Video, YUV file or address to open"), QStringLiteral("[file]"));
    parser.process(app);

    MainWindow window;
    window.show();
    if (const QStringList files = parser.positionalArguments(); !files.isEmpty()) {
        const QString path = files.first().contains(QStringLiteral("://")) ? files.first() : QFileInfo(files.first()).absoluteFilePath();
        QTimer::singleShot(0, &window, [&window, path] { window.openPath(path); });
    }
    return app.exec();
}
