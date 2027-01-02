// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "app/AppModel.h"
#include "app/LaunchOptions.h"
#include "Network/WinsockInit.h"
#include "UI/CrashHandler.h"
#include "UI/DesktopShellCopy.h"
#include "UI/DishTokens.h"
#include "UI/FontStacks.h"
#include "UI/Theme.h"
#include "core/thread/TrackedMutex.h"
#include "Util/Localization.h"
#include "qml/QmlEntryPoint.h"
#include "source/net/DeepLinkCodec.h"
#include "source/store/InstallDefaults.h"
#include "source/system/SingleInstanceGuard.h"
#include "source/system/Win32TaskbarGateway.h"
#include "update/UpdateHandoff.h"

#include <QCommandLineParser>
#include <QFont>
#include <QGuiApplication>
#include <QIcon>
#include <QLocale>
#include <QString>
#include <QStringList>
#include <QTextStream>
#include <QTranslator>

#include <sodium.h>

#include <cstdio>
#include <memory>
#include <utility>

// Pulls windows.h / shobjidl.h last so Win32 macros never reach Qt headers.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <shobjidl.h>

namespace {

// What Qt keys the settings store and the per-user data directory on. Set before anything reads a
// QSettings, or the first reader creates the store under a different name.
void applyApplicationIdentity() {
    QCoreApplication::setOrganizationName(QStringLiteral("TinkerNorth"));
    QCoreApplication::setOrganizationDomain(QStringLiteral("tinkernorth.com"));
    QCoreApplication::setApplicationName(QStringLiteral("Dish"));
}

// loadCatalog walks QLocale::uiLanguages(), so Windows' preferred UI language wins over the
// regional format setting - two settings that routinely disagree. English is a real catalogue
// rather than the untranslated fallback, because %n plural forms have to come from somewhere and a
// source string can only carry one of them.
//
// The `static` is deliberate: QCoreApplication holds the translator by pointer for as long as it
// lives, so it has to outlive the call that installs it.
void installUiTranslator() {
    static QTranslator translator;
    if (dish::i18n::loadCatalog(translator, QLocale::system())) {
        QCoreApplication::installTranslator(&translator);
    }
}

// The icon and the font ladder, neither of which Qt can find on its own here.
void applyUiAppearance(QGuiApplication& app) {
    // dish.rc embeds the icon into the PE resource section, which Qt cannot see: without this the
    // window shows Qt's generic icon in Alt-Tab and the running taskbar. QIcon picks the best size
    // per DPI from the same .ico.
    app.setWindowIcon(QIcon(QStringLiteral(":/dish.ico")));

    // Dish 1.0 uses Windows' native system UI font stack (Segoe UI Variable Text
    // with Segoe UI fallback, D-0 / D-76).
    QFont uiFont(dish::ui::preferredSansFamily());
    uiFont.setPixelSize(DishTokens::Text::body.size);
    app.setFont(uiFont);
}

// Long because it is the boot order, and the order is the point: the crash handler before
// anything that can fault, the update hand-off before anything an installer would have to wait
// for, Winsock and libsodium before the application that assumes them.
int runMain(int argc, char* argv[]) {
    // FIRST, before any other subsystem can fault, so a crash still leaves a minidump behind.
    dish::crash::install();
    dish::thread::setThreadRole(dish::thread::ThreadRole::Gui);

    // The auto-update boot gate, deliberately here: before Winsock, libsodium and QGuiApplication,
    // so a staged installer is handed the machine while this process still owns nothing but a crash
    // handler. A true return means the installer is running and waiting for this pid, so main must
    // leave immediately and quietly. Every failure path inside returns false and continues a
    // completely normal startup.
    if (dish::update::UpdateHandoff::runStartupHandoff(argc, argv)) { return 0; }

    // Stable Windows 11 taskbar/Jump List identity, set before any window or
    // shell surface is created.
    ::SetCurrentProcessExplicitAppUserModelID(dish::source::Win32TaskbarGateway::kAppUserModelId);

    // QGuiApplication, not QApplication: no QWidget is ever constructed, so the widgets module
    // stays out of the process. Constructed before SingleInstanceGuard so QLocalServer/Socket
    // can run its activation handoff cleanly without touching AppModel or SDL.
    QGuiApplication app(argc, argv);
    applyApplicationIdentity();

    QCommandLineParser parser;
    dish::addLaunchOptions(parser);
    QStringList qtArgs = app.arguments();
    bool forceHandheld = false;
    for (QString& arg : qtArgs) {
        if (arg.compare(QLatin1String("--background"), Qt::CaseInsensitive) == 0) {
            arg = QStringLiteral("--background");
        } else if (arg.compare(QLatin1String("/handheld"), Qt::CaseInsensitive) == 0) {
            forceHandheld = true;
            arg = QStringLiteral("--handheld");
        }
    }
    parser.parse(qtArgs);
    const bool startInBackground = parser.isSet(QStringLiteral("background"));
    forceHandheld = forceHandheld || parser.isSet(QStringLiteral("handheld"));
    QString initialDeepLink;
    for (const QString& pos : parser.positionalArguments()) {
        if (dish::net::parseDishDeepLink(pos.toStdString()).has_value()) {
            initialDeepLink = pos;
            break;
        }
    }

    // Single-instance activation and dish:// protocol handoff (N-12). Runs after
    // UpdateHandoff::runStartupHandoff() so an OTA handoff never collides with it.
    dish::source::SingleInstanceGuard singleInstance;
    if (!singleInstance.tryAcquirePrimary()) {
        singleInstance.forwardToPrimary(initialDeepLink);
        return 0;
    }

    // Held for the process lifetime so a racing launch's update boot gate sees
    // this process owns the update lifecycle.
    const dish::update::RunningInstanceMutex runningInstance(
        dish::update::UpdateHandoff::kRunningMutexName);

    // Every network call assumes Winsock is up; this RAII guard holds it for the lifetime of
    // `main`, which is why it is not tucked into a helper.
    dish::net::WinsockInit winsock;
    if (!winsock.ok()) {
        // Before any logger exists, so stderr is the only channel and the exit code is the report.
        // Qt's stream over the CRT handle writes the same bytes fprintf would, with no result to
        // discard and no iostream failure state to answer for.
        QTextStream(stderr) << "dish: WSAStartup failed\n";
        return 1;
    }

    if (sodium_init() < 0) {
        QTextStream(stderr) << "dish: libsodium initialisation failed\n";
        return 1;
    }

    dish::source::applyInstallDefaultsFromRegistry();
    installUiTranslator();
    applyUiAppearance(app);

    // runQmlApp owns the engine and chrome, and exposes the model to QML as the `App` singleton.
    auto model = std::make_unique<dish::AppModel>(dish::AppModel::Surroundings::ofThisPc());
    model->themeController()->setHooks(
        [] { return dish::ui::detectSystemAppearance(); },
        [](dish::ui::Appearance appearance) { dish::ui::setActiveAppearance(appearance); });
    if (auto* bg = model->background(); bg != nullptr) {
        bg->setNoticeFormatter([](dish::composer::BackgroundNoticeKind kind) {
            const auto copy = dish::ui::DesktopShellCopy::backgroundNotice(kind);
            return std::pair{copy.title, copy.body};
        });
    }
    model->setShellCopy(dish::ui::DesktopShellCopy::trayCopy(),
                        dish::ui::DesktopShellCopy::taskbarCopy());
    model->start();
    dish::qml::StartupOptions options;
    options.initialDeepLink = std::move(initialDeepLink);
    options.startInBackground = startInBackground;
    options.forceHandheld = forceHandheld;
    options.singleInstance = &singleInstance;
    return dish::qml::runQmlApp(*model, options);
}

} // namespace

int main(int argc, char* argv[]) {
    try {
        return runMain(argc, argv);
    } catch (...) { return 1; }
}
