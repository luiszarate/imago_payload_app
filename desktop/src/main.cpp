// Imago Payload Control for Windows and Linux: the operator screen in Qt Quick over the shared
// C++ core, video decoded with FFmpeg, controllers through SDL.

#include "app/AppModel.h"
#include "app/SystemIntegration.h"

#include <QCommandLineParser>
#include <QDebug>
#include <QFileInfo>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QIcon>
#include <QQmlApplicationEngine>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTimer>

#include <algorithm>
#include <memory>

namespace {

void loadFonts() {
    const char* files[] = {"manrope_400", "manrope_500", "manrope_600", "manrope_700",
                           "space_grotesk_500", "space_grotesk_600", "space_grotesk_700"};
    for (const char* file : files) {
        if (QFontDatabase::addApplicationFont(QStringLiteral(":/fonts/%1.ttf").arg(QLatin1String(file))) < 0) {
            qWarning() << "Cannot load font" << file;
        }
    }
    QFontDatabase::addApplicationFont(QStringLiteral(":/qt/qml/Imago/resources/fonts/MaterialIcons-Regular.ttf"));
}

/// The view source for --view; -1 if unknown.
int viewSource(const QString& name) {
    const QString n = name.toLower();
    if (n == QLatin1String("eo-ir")) return IMAGO_VIEW_EO_IR;
    if (n == QLatin1String("eo")) return IMAGO_VIEW_EO;
    if (n == QLatin1String("ir")) return IMAGO_VIEW_IR;
    if (n == QLatin1String("ir-eo")) return IMAGO_VIEW_IR_EO;
    if (n == QLatin1String("sync")) return IMAGO_VIEW_SYNC;
    if (n == QLatin1String("side-by-side")) return IMAGO_VIEW_SIDE_BY_SIDE;
    return -1;
}

} // namespace

int main(int argc, char* argv[]) {
    QGuiApplication app(argc, argv);
    QGuiApplication::setOrganizationName(QStringLiteral("Imago Aerospace"));
    QGuiApplication::setOrganizationDomain(QStringLiteral("imago.aero"));
    QGuiApplication::setApplicationName(QStringLiteral("Imago Payload Control"));
    QGuiApplication::setApplicationVersion(QStringLiteral(IMAGO_APP_VERSION));
    QGuiApplication::setDesktopFileName(QStringLiteral("aero.imago.PayloadControl"));
    QGuiApplication::setWindowIcon(QIcon(QStringLiteral(":/images/icon/imago-payload-control.png")));

    // Development aids: screenshots of the UI without touching it.
    QCommandLineParser parser;
    parser.addHelpOption();
    parser.addVersionOption();
    const QCommandLineOption screenshot(QStringLiteral("screenshot"), QStringLiteral("Save the window to <file> and quit."),
                                        QStringLiteral("file"));
    const QCommandLineOption delay(QStringLiteral("delay"), QStringLiteral("Wait <ms> before the screenshot."),
                                   QStringLiteral("ms"), QStringLiteral("1500"));
    const QCommandLineOption profile(QStringLiteral("profile"), QStringLiteral("Select the profile named <name>."),
                                     QStringLiteral("name"));
    const QCommandLineOption connectNow(QStringLiteral("connect"), QStringLiteral("Connect with the selected profile."));
    const QCommandLineOption viewOnly(QStringLiteral("view-only"),
                                      QStringLiteral("Connect view only this run, without changing the profile."));
    const QCommandLineOption open(QStringLiteral("open"),
                                  QStringLiteral("Open settings, connections or hud; or, a moment before the "
                                                 "screenshot, the payload panel (payload) or the thermal bar's web "
                                                 "isotherm panel (isotherm, with --view ir)."),
                                  QStringLiteral("page"));
    const QCommandLineOption windowSize(QStringLiteral("window-size"),
                                        QStringLiteral("Main window size: <width>x<height>."), QStringLiteral("size"));
    const QCommandLineOption view(QStringLiteral("view"),
                                  QStringLiteral("Once the payload is up, switch to <view>: eo-ir, eo, ir, ir-eo, sync or "
                                                 "side-by-side."),
                                  QStringLiteral("view"));
    const QCommandLineOption media(QStringLiteral("media"),
                                   QStringLiteral("Open the Media window; --screenshot then saves that window."));
    const QCommandLineOption mediaSize(QStringLiteral("media-size"),
                                       QStringLiteral("Media window size: <width>x<height>, or min."),
                                       QStringLiteral("size"));
    const QCommandLineOption mediaDemo(QStringLiteral("media-demo"),
                                       QStringLiteral("Once the list is in: select, download, pause (download with "
                                                      "the live video paused), ask (live video question), delete "
                                                      "(confirmation), preview or preview-ir."),
                                       QStringLiteral("action"));
    const QCommandLineOption mediaFolder(QStringLiteral("media-folder"),
                                         QStringLiteral("Download Media to <dir> this run, without saving it."),
                                         QStringLiteral("dir"));
    parser.addOptions(
        {screenshot, delay, profile, connectNow, viewOnly, open, windowSize, view, media, mediaSize, mediaDemo,
         mediaFolder});
    parser.process(app);
    const int startView = parser.isSet(view) ? viewSource(parser.value(view)) : -1;
    if (parser.isSet(view) && startView < 0) {
        qWarning() << "Unknown view" << parser.value(view);
        return 1;
    }

    SystemIntegration::configureTimers();
    loadFonts();
    QGuiApplication::setFont(QFont(QStringLiteral("Manrope"), 10));
    QQuickStyle::setStyle(QStringLiteral("Material"));

    AppModel model(nullptr);
    AppModel::setInstance(&model);

    if (parser.isSet(mediaSize)) {
        const QString text = parser.value(mediaSize).toLower();
        const QStringList parts = text.split(QLatin1Char('x'));
        // "min": 1 x 1, which the window raises to its minimum size.
        model.media()->setStartSize(text == QLatin1String("min") ? QSize(1, 1)
                                    : parts.size() == 2       ? QSize(parts[0].toInt(), parts[1].toInt())
                                                              : QSize());
    }
    if (parser.isSet(mediaDemo)) {
        model.media()->setDemo(parser.value(mediaDemo));
    }
    if (parser.isSet(mediaFolder)) {
        model.media()->overrideFolder(QFileInfo(parser.value(mediaFolder)).absoluteFilePath());
    }

    QQmlApplicationEngine engine;
    engine.addImageProvider(QStringLiteral("media"), new MediaImageProvider(model.media()->thumbnails()));
    QObject::connect(&engine, &QQmlApplicationEngine::objectCreationFailed, &app,
                     [] { QCoreApplication::exit(1); }, Qt::QueuedConnection);
    engine.loadFromModule("Imago", "Main");
    if (engine.rootObjects().isEmpty()) {
        return 1;
    }
    auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    if (window != nullptr) {
        model.attachWindow(window);
        const QStringList asked = parser.value(windowSize).toLower().split(QLatin1Char('x'));
        if (asked.size() == 2) {
            window->resize(asked[0].toInt(), asked[1].toInt());
        }
    }

    if (parser.isSet(profile)) {
        for (const QVariant& p : model.profiles()) {
            if (p.toMap().value(QStringLiteral("name")).toString() == parser.value(profile)) {
                model.selectProfile(p.toMap().value(QStringLiteral("id")).toString());
            }
        }
    }
    if (startView >= 0) {
        // Once, on the first link up of the session.
        auto once = std::make_shared<QMetaObject::Connection>();
        *once = QObject::connect(&model, &AppModel::linkChanged, &model, [&model, startView, once] {
            if (model.link().up) {
                QObject::disconnect(*once);
                model.setView(startView);
            }
        });
    }
    model.setViewOnlyThisRun(parser.isSet(viewOnly));
    if (parser.isSet(connectNow)) {
        model.connectToPayload();
    }
    if (parser.isSet(media)) {
        model.media()->setOpen(true);
    }
    // The panels are the popups of their buttons: opened shortly before the screenshot, once the
    // payload has answered.
    if (const QString page = parser.value(open); page == QLatin1String("payload") || page == QLatin1String("isotherm")) {
        const QString name = page == QLatin1String("payload") ? QStringLiteral("payloadPanel")
                                                              : QStringLiteral("webIsothermPanel");
        QTimer::singleShot(std::max(0, parser.value(delay).toInt() - 1500), &app, [window, name] {
            if (QObject* panel = window != nullptr ? window->findChild<QObject*>(name) : nullptr) {
                QMetaObject::invokeMethod(panel, "open");
            } else {
                qWarning() << "No" << name;
            }
        });
    } else if (parser.isSet(open)) {
        model.setProperty(page == QLatin1String("hud")           ? "showHud"
                          : page == QLatin1String("connections") ? "showConnections"
                                                                 : "showSettings",
                          true);
    }
    if (parser.isSet(screenshot) && window != nullptr) {
        const QString file = parser.value(screenshot);
        const bool grabMedia = parser.isSet(media);
        QTimer::singleShot(parser.value(delay).toInt(), &app, [window, file, &model, grabMedia] {
            QQuickWindow* shown = window;
            if (grabMedia) {
                for (QWindow* w : QGuiApplication::topLevelWindows()) {
                    if (w->objectName() == QLatin1String("mediaWindow")) shown = qobject_cast<QQuickWindow*>(w);
                }
            }
            const bool saved = shown != nullptr && shown->grabWindow().save(file);
            // The software renderer of headless runs does not draw video: the decoded picture too.
            if (const QImage picture = model.videoSnapshot(); !picture.isNull()) {
                picture.save(QFileInfo(file).path() + QStringLiteral("/") + QFileInfo(file).completeBaseName() +
                             QStringLiteral("-video.png"));
            }
            qInfo() << (saved ? "Saved" : "Could not save") << file << "connected:" << model.isConnected()
                    << "link:" << model.link().up << "video:" << model.videoActive() << model.videoWidth()
                    << "x" << model.videoHeight() << model.connectError();
            QCoreApplication::exit(saved ? 0 : 1);
        });
    }

    const int result = QGuiApplication::exec();
    model.disconnectFromPayload();
    return result;
}
