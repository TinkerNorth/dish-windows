// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/QmlEntryPoint.h"

#include "app/AppModel.h"
#include "Input/GamepadNavBridge.h"
#include "Network/MoonlightControlChannel.h"
#include "Network/MoonlightManager.h"
#include "Network/SatelliteClient.h"
#include "Network/WifiConnection.h"
#include "core/moonlight/MoonlightControl.h"
#include "source/input/DesktopInputCapture.h"
#include "source/library/AppArtworkCache.h"
#include "composer/MediaPipelineSupervisor.h"
#include "composer/MultiStreamController.h"
#include "qml/AppArtworkImageProvider.h"
#include "qml/AppLibraryViewModel.h"
#include "qml/AppViewModel.h"
#include "qml/ApplyBindingViewModel.h"
#include "qml/BindingSetupViewModel.h"
#include "qml/ConnectionListModel.h"
#include "qml/ConnectionsViewModel.h"
#include "qml/ControllersViewModel.h"
#include "qml/DiagnosticsViewModel.h"
#include "qml/PlayTelemetryModel.h"
#include "qml/PlayUiController.h"
#include "qml/PlayViewModel.h"
#include "qml/ScreenVideoItem.h"
#include "qml/SettingsViewModel.h"
#include "qml/SlotListModel.h"
#include "qml/StreamSettingsViewModel.h"
#include "qml/UpdateViewModel.h"
#include "qml/chrome/ChromeBridge.h"
#include "qml/chrome/ForeignTypes.h"
#include "qml/chrome/FramelessWindowChrome.h"
#include "qml/chrome/ThemeBridge.h"
#include "qml/chrome/TokensBridge.h"
#include "UI/Theme.h"
#include "UI/common/ExternalLink.h"
#include "source/system/SingleInstanceGuard.h"

#include <QByteArray>
#include <QEvent>
#include <QFile>
#include <QGuiApplication>
#include <QHash>
#include <QImage>
#include <QPainter>
#include <QPen>
#include <QQmlApplicationEngine>
#include <QQmlExtensionPlugin>
#include <QQuickImageProvider>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QStyleHints>
#include <QSvgRenderer>
#include <QWindow>
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
#include <QAccessibilityHints>
#endif
#include <qqml.h>

#include <algorithm>
#include <array>
#include <memory>
#include <mutex>
#include <utility>

Q_IMPORT_QML_PLUGIN(DishKitFacePlugin)

namespace dish::qml {

namespace {

class BrandGlyphImageProvider final : public QQuickImageProvider {
  public:
    BrandGlyphImageProvider()
        : QQuickImageProvider(QQuickImageProvider::Image,
                              QQmlImageProviderBase::ForceAsynchronousImageLoading) {}

    QImage requestImage(const QString& id, QSize* size, const QSize& requestedSize) override {
        const qsizetype slash = id.indexOf(QLatin1Char('/'));
        const QString asset = slash >= 0 ? id.left(slash) : id;
        const QString hex = slash >= 0 ? id.mid(slash + 1) : QString();
        static const QRegularExpression kSafeAsset(QStringLiteral("^[a-z0-9-]+$"));
        if (!kSafeAsset.match(asset).hasMatch()) { return {}; }

        const QSize clampedReq =
            requestedSize.isValid() && !requestedSize.isEmpty()
                ? QSize(std::clamp(requestedSize.width(), 1, kMaxGlyphExtentPx),
                        std::clamp(requestedSize.height(), 1, kMaxGlyphExtentPx))
                : QSize();
        const QString cacheKey = QStringLiteral("%1@%2x%3")
                                     .arg(id)
                                     .arg(clampedReq.isValid() ? clampedReq.width() : 0)
                                     .arg(clampedReq.isValid() ? clampedReq.height() : 0);
        {
            const std::lock_guard<std::mutex> lock(cacheMtx_);
            if (const auto it = imageCache_.constFind(cacheKey); it != imageCache_.constEnd()) {
                if (size != nullptr) { *size = it.value().size(); }
                return it.value();
            }
        }

        std::shared_ptr<CachedSvg> svgEntry;
        {
            const std::lock_guard<std::mutex> lock(cacheMtx_);
            if (const auto it = svgCache_.constFind(asset); it != svgCache_.constEnd()) {
                svgEntry = it.value();
            }
        }
        if (!svgEntry) {
            QFile file(QStringLiteral(":/brand/") + asset + QStringLiteral(".svg"));
            if (!file.open(QIODevice::ReadOnly)) { return {}; }
            const QByteArray svgBytes = file.readAll();
            if (svgBytes.isEmpty()) { return {}; }
            auto parsed = std::make_shared<CachedSvg>();
            parsed->renderer = std::make_unique<QSvgRenderer>(svgBytes);
            if (!parsed->renderer->isValid()) { return {}; }

            const std::lock_guard<std::mutex> lock(cacheMtx_);
            if (const auto it = svgCache_.constFind(asset); it != svgCache_.constEnd()) {
                svgEntry = it.value();
            } else {
                svgCache_.insert(asset, parsed);
                svgEntry = std::move(parsed);
            }
        }

        // Rasterize outside cacheMtx_ on Qt's image-loader worker thread using the cached parsed
        // QSvgRenderer (serialized per-asset via renderMtx). The GUI thread never stalls on SVG
        // parsing or rasterization.
        QSize target;
        QImage img;
        {
            const std::lock_guard<std::mutex> renderLock(svgEntry->renderMtx);
            target = clampedReq.isValid() ? clampedReq : svgEntry->renderer->defaultSize();
            if (target.isEmpty()) {
                target = QSize(32, 32);
            } else {
                target = QSize(std::clamp(target.width(), 1, kMaxGlyphExtentPx),
                               std::clamp(target.height(), 1, kMaxGlyphExtentPx));
            }
            img = QImage(target, QImage::Format_ARGB32_Premultiplied);
            img.fill(Qt::transparent);
            QPainter painter(&img);
            painter.setRenderHint(QPainter::Antialiasing, true);
            painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
            svgEntry->renderer->render(&painter, QRectF(QPointF(0.0, 0.0), QSizeF(target)));
            if (!hex.isEmpty()) {
                const QColor tint(QStringLiteral("#") + hex);
                if (tint.isValid()) {
                    painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
                    painter.fillRect(img.rect(), tint);
                }
            }
            painter.end();
        }
        if (size != nullptr) { *size = target; }

        {
            const std::lock_guard<std::mutex> lock(cacheMtx_);
            if (imageCache_.size() >= kMaxCachedImages) { imageCache_.clear(); }
            imageCache_.insert(cacheKey, img);
        }
        return img;
    }

  private:
    struct CachedSvg {
        std::mutex renderMtx;
        std::unique_ptr<QSvgRenderer> renderer;
    };

    static constexpr int kMaxGlyphExtentPx = 512;
    static constexpr qsizetype kMaxCachedImages = 256;
    std::mutex cacheMtx_;
    QHash<QString, std::shared_ptr<CachedSvg>> svgCache_;
    QHash<QString, QImage> imageCache_;
};

// Lightweight async vector-stroke provider for rounded dashed borders (ActionCard, WizardBanner) so
// QML cards never allocate per-item software Canvas 2D contexts or JS FBOs.
class UiVectorImageProvider final : public QQuickImageProvider {
  public:
    UiVectorImageProvider()
        : QQuickImageProvider(QQuickImageProvider::Image,
                              QQmlImageProviderBase::ForceAsynchronousImageLoading) {}

    QImage requestImage(const QString& id, QSize* size, const QSize& requestedSize) override {
        const QStringList parts = id.split(QLatin1Char('/'));
        if (parts.size() != 4 || parts[0] != QLatin1String("dashed-rect")) { return {}; }

        bool radiusOk = false;
        bool dprOk = false;
        const double radius = std::clamp(parts[1].toDouble(&radiusOk), 0.0, 64.0);
        const int dpr100 = std::clamp(parts[2].toInt(&dprOk), 50, 400);
        const QColor color(QStringLiteral("#") + parts[3]);
        if (!radiusOk || !dprOk || !color.isValid()) { return {}; }

        if (!requestedSize.isValid() || requestedSize.width() < 2 || requestedSize.height() < 2) {
            return {};
        }
        const QSize clamped(std::min(requestedSize.width(), 4096),
                            std::min(requestedSize.height(), 4096));
        const QString cacheKey =
            QStringLiteral("%1@%2x%3").arg(id).arg(clamped.width()).arg(clamped.height());
        {
            const std::lock_guard<std::mutex> lock(cacheMtx_);
            if (const auto it = imageCache_.constFind(cacheKey); it != imageCache_.constEnd()) {
                if (size != nullptr) { *size = it.value().size(); }
                return it.value();
            }
        }

        const double dpr = static_cast<double>(dpr100) / 100.0;
        const double logicalW = static_cast<double>(clamped.width()) / dpr;
        const double logicalH = static_cast<double>(clamped.height()) / dpr;
        if (logicalW < 2.0 || logicalH < 2.0) { return {}; }

        QImage img(clamped, QImage::Format_ARGB32_Premultiplied);
        img.fill(Qt::transparent);
        QPainter painter(&img);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.scale(dpr, dpr);
        QPen pen(color, 1.0, Qt::CustomDashLine, Qt::FlatCap, Qt::RoundJoin);
        pen.setDashPattern({3.0, 3.0});
        painter.setPen(pen);
        painter.setBrush(Qt::NoBrush);
        painter.drawRoundedRect(QRectF(0.5, 0.5, logicalW - 1.0, logicalH - 1.0), radius, radius);
        painter.end();

        if (size != nullptr) { *size = clamped; }
        {
            const std::lock_guard<std::mutex> lock(cacheMtx_);
            if (imageCache_.size() >= kMaxCachedImages) { imageCache_.clear(); }
            imageCache_.insert(cacheKey, img);
        }
        return img;
    }

  private:
    static constexpr qsizetype kMaxCachedImages = 128;
    std::mutex cacheMtx_;
    QHash<QString, QImage> imageCache_;
};

void registerListModelTypes() {
    qmlRegisterUncreatableType<dish::qml::SlotListModel>(
        "Dish.Chrome", 1, 0, "SlotListModel",
        QStringLiteral("SlotListModel is owned by AppViewModel"));
    qmlRegisterUncreatableType<dish::qml::ConnectionListModel>(
        "Dish.Chrome", 1, 0, "ConnectionListModel",
        QStringLiteral("ConnectionListModel is owned by AppViewModel"));
    qmlRegisterUncreatableType<dish::input::GamepadNavBridge>(
        "Dish.Chrome", 1, 0, "GamepadNavBridge",
        QStringLiteral("GamepadNavBridge is owned by AppViewModel"));
    qmlRegisterUncreatableType<dish::qml::AppLibraryModel>(
        "Dish.Chrome", 1, 0, "AppLibraryModel",
        QStringLiteral("AppLibraryModel is owned by AppViewModel"));
    qmlRegisterUncreatableType<dish::qml::PlayUiController>(
        "Dish.Chrome", 1, 0, "PlayUiController",
        QStringLiteral("PlayUiController is owned by AppViewModel"));
    qmlRegisterUncreatableType<dish::qml::UpdateViewModel>(
        "Dish.Chrome", 1, 0, "UpdateViewModel",
        QStringLiteral("UpdateViewModel is owned by AppViewModel"));
    qmlRegisterUncreatableType<dish::qml::ApplyBindingViewModel>(
        "Dish.Chrome", 1, 0, "ApplyBindingViewModel",
        QStringLiteral("ApplyBindingViewModel is owned by AppViewModel"));
    qmlRegisterUncreatableType<dish::qml::SettingsViewModel>(
        "Dish.Chrome", 1, 0, "SettingsViewModel",
        QStringLiteral("SettingsViewModel is owned by AppViewModel"));
    qmlRegisterUncreatableType<dish::qml::StreamSettingsViewModel>(
        "Dish.Chrome", 1, 0, "StreamSettingsViewModel",
        QStringLiteral("StreamSettingsViewModel is owned by AppViewModel"));
    qmlRegisterUncreatableType<dish::qml::AppLibraryViewModel>(
        "Dish.Chrome", 1, 0, "AppLibraryViewModel",
        QStringLiteral("AppLibraryViewModel is owned by AppViewModel"));
    qmlRegisterUncreatableType<dish::qml::ConnectionsViewModel>(
        "Dish.Chrome", 1, 0, "ConnectionsViewModel",
        QStringLiteral("ConnectionsViewModel is owned by AppViewModel"));
    qmlRegisterUncreatableType<dish::qml::ControllersViewModel>(
        "Dish.Chrome", 1, 0, "ControllersViewModel",
        QStringLiteral("ControllersViewModel is owned by AppViewModel"));
    qmlRegisterUncreatableType<dish::qml::BindingSetupViewModel>(
        "Dish.Chrome", 1, 0, "BindingSetupViewModel",
        QStringLiteral("BindingSetupViewModel is owned by AppViewModel"));
    qmlRegisterUncreatableType<dish::qml::PlayViewModel>(
        "Dish.Chrome", 1, 0, "PlayViewModel",
        QStringLiteral("PlayViewModel is owned by AppViewModel"));
    qmlRegisterUncreatableType<dish::qml::PlayTelemetryModel>(
        "Dish.Chrome", 1, 0, "PlayTelemetryModel",
        QStringLiteral("PlayTelemetryModel is owned by PlayViewModel"));
    qmlRegisterUncreatableType<dish::qml::DiagnosticsViewModel>(
        "Dish.Chrome", 1, 0, "DiagnosticsViewModel",
        QStringLiteral("DiagnosticsViewModel is owned by AppViewModel"));
    qmlRegisterType<dish::qml::ScreenVideoItem>("Dish.Chrome", 1, 0, "ScreenVideoItem");
}

void resolveStartupAppearance(dish::AppModel& model) {
    const auto mode = model.themeStore()->mode();
    const auto appearance = mode == dish::source::ThemeMode::Light ? dish::ui::Appearance::Light
                            : mode == dish::source::ThemeMode::Dark
                                ? dish::ui::Appearance::Dark
                                : dish::ui::detectSystemAppearance();
    dish::ui::setContrastThemeActive(dish::ui::detectWindowsContrastTheme());
    dish::ui::setActiveAppearance(appearance);
}

struct ChromeBridges {
    dish::chrome::ChromeBridge* chrome = nullptr;
    dish::chrome::ThemeBridge* theme = nullptr;
    dish::chrome::TokensBridge* tokens = nullptr;
};

// Re-reads Windows Contrast Theme system colours (D-46), OS light/dark preference,
// and Windows TextScaleFactor whenever QEvent::ThemeChange fires.
class SystemThemeEventFilter : public QObject {
  public:
    SystemThemeEventFilter(
        ChromeBridges bridges, dish::AppModel* model,
        std::shared_ptr<std::unique_ptr<dish::chrome::FramelessWindowChrome>> chromeHolder,
        QObject* parent = nullptr)
        : QObject(parent), bridges_(bridges), model_(model),
          chromeHolder_(std::move(chromeHolder)) {}

    void syncFromSystem() {
        if (model_ != nullptr && model_->themeStore()->mode() == dish::source::ThemeMode::System) {
            dish::ui::setContrastThemeActive(dish::ui::detectWindowsContrastTheme());
            dish::ui::setActiveAppearance(dish::ui::detectSystemAppearance());
        } else {
            dish::ui::syncSystemContrastTheme();
        }
        const bool dark = dish::ui::activeAppearance() == dish::ui::Appearance::Dark;
        const bool contrast = dish::ui::contrastThemeActive();
        if (bridges_.theme != nullptr) { bridges_.theme->refresh(); }
        if (bridges_.tokens != nullptr) { bridges_.tokens->refreshSystemPreferences(); }
        if (bridges_.chrome != nullptr) {
            bridges_.chrome->setDark(dark);
            bridges_.chrome->setMicaActive(false);
        }
        if (chromeHolder_ != nullptr && *chromeHolder_ != nullptr) {
            (*chromeHolder_)->applyWindowChromeStyle(dark, contrast);
        }
    }

  protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (event != nullptr && event->type() == QEvent::ThemeChange) { syncFromSystem(); }
        return QObject::eventFilter(watched, event);
    }

  private:
    ChromeBridges bridges_;
    dish::AppModel* model_ = nullptr;
    std::shared_ptr<std::unique_ptr<dish::chrome::FramelessWindowChrome>> chromeHolder_;
};

class ScopedAppInstanceGuard {
  public:
    explicit ScopedAppInstanceGuard(dish::qml::AppViewModel* appVm) {
        dish::chrome::AppViewModelForeign::setInstance(appVm);
    }
    ~ScopedAppInstanceGuard() { dish::chrome::AppViewModelForeign::setInstance(nullptr); }
    ScopedAppInstanceGuard(const ScopedAppInstanceGuard&) = delete;
    ScopedAppInstanceGuard& operator=(const ScopedAppInstanceGuard&) = delete;
};

class ScopedWindowChromeGuard {
  public:
    ScopedWindowChromeGuard(
        std::shared_ptr<std::unique_ptr<dish::chrome::FramelessWindowChrome>> holder,
        dish::chrome::ChromeBridge* bridge, dish::AppModel* model)
        : holder_(std::move(holder)), bridge_(bridge), model_(model) {}

    ~ScopedWindowChromeGuard() {
        if (model_ != nullptr) {
            if (auto* taskbar = model_->taskbar(); taskbar != nullptr) {
                taskbar->attachWindow(nullptr);
            }
            if (auto* media = model_->mediaSupervisor(); media != nullptr) {
                media->attachSmtcWindow(nullptr);
                media->setTargetPlayWindow(nullptr);
            }
        }
        if (bridge_ != nullptr) {
            bridge_->setChrome(nullptr);
            bridge_->setMediaSupervisor(nullptr);
            bridge_->setMoonlightManager(nullptr);
            bridge_->setDesktopInputCapture(nullptr);
        }
        if (holder_ != nullptr && *holder_ != nullptr) {
            if (qApp != nullptr) { qApp->removeNativeEventFilter(holder_->get()); }
            holder_->reset();
        }
    }

    ScopedWindowChromeGuard(const ScopedWindowChromeGuard&) = delete;
    ScopedWindowChromeGuard& operator=(const ScopedWindowChromeGuard&) = delete;

  private:
    std::shared_ptr<std::unique_ptr<dish::chrome::FramelessWindowChrome>> holder_;
    dish::chrome::ChromeBridge* bridge_ = nullptr;
    dish::AppModel* model_ = nullptr;
};

class ScopedViewModelSinksGuard {
  public:
    explicit ScopedViewModelSinksGuard(dish::qml::AppViewModel* appVm) : appVm_(appVm) {}
    ~ScopedViewModelSinksGuard() {
        if (appVm_ != nullptr) {
            if (auto* settings = appVm_->settings(); settings != nullptr) {
                settings->setThemeAppliedSink({});
            }
            appVm_->setExternalOpenSink({});
        }
    }
    ScopedViewModelSinksGuard(const ScopedViewModelSinksGuard&) = delete;
    ScopedViewModelSinksGuard& operator=(const ScopedViewModelSinksGuard&) = delete;

  private:
    dish::qml::AppViewModel* appVm_ = nullptr;
};

class ScopedEventFilterGuard {
  public:
    ScopedEventFilterGuard(QCoreApplication* app, QObject* filter) : app_(app), filter_(filter) {
        if (app_ != nullptr && filter_ != nullptr) { app_->installEventFilter(filter_); }
    }
    ~ScopedEventFilterGuard() {
        if (app_ != nullptr && filter_ != nullptr) { app_->removeEventFilter(filter_); }
    }
    ScopedEventFilterGuard(const ScopedEventFilterGuard&) = delete;
    ScopedEventFilterGuard& operator=(const ScopedEventFilterGuard&) = delete;

  private:
    QCoreApplication* app_ = nullptr;
    QObject* filter_ = nullptr;
};

// Registered BY INSTANCE, not via QML_SINGLETON: under this target's LTCG (/GL) the generated
// QQmlModuleRegistration static initializer is stripped. Stack-owned in runQmlApp() so they
// strictly outlive the QQmlApplicationEngine and tear down deterministically before AppModel dies.
void registerChromeSingletons(ChromeBridges bridges) {
    QQmlEngine::setObjectOwnership(bridges.chrome, QQmlEngine::CppOwnership);
    QQmlEngine::setObjectOwnership(bridges.theme, QQmlEngine::CppOwnership);
    QQmlEngine::setObjectOwnership(bridges.tokens, QQmlEngine::CppOwnership);
    qmlRegisterSingletonInstance("Dish.Chrome", 1, 0, "ChromeBridge", bridges.chrome);
    qmlRegisterSingletonInstance("Dish.Chrome", 1, 0, "Theme", bridges.theme);
    qmlRegisterSingletonInstance("Dish.Chrome", 1, 0, "Tokens", bridges.tokens);
}

void registerAppSingleton(dish::qml::AppViewModel& appVm) {
    QQmlEngine::setObjectOwnership(&appVm, QQmlEngine::CppOwnership);
    QQmlEngine::setObjectOwnership(appVm.connections(), QQmlEngine::CppOwnership);
    QQmlEngine::setObjectOwnership(appVm.controllers(), QQmlEngine::CppOwnership);
    QQmlEngine::setObjectOwnership(appVm.setup(), QQmlEngine::CppOwnership);
    QQmlEngine::setObjectOwnership(appVm.apply(), QQmlEngine::CppOwnership);
    QQmlEngine::setObjectOwnership(appVm.settings(), QQmlEngine::CppOwnership);
    QQmlEngine::setObjectOwnership(appVm.streamSettings(), QQmlEngine::CppOwnership);
    QQmlEngine::setObjectOwnership(appVm.library(), QQmlEngine::CppOwnership);
    QQmlEngine::setObjectOwnership(appVm.play(), QQmlEngine::CppOwnership);
    QQmlEngine::setObjectOwnership(appVm.play()->overlay(), QQmlEngine::CppOwnership);
    QQmlEngine::setObjectOwnership(appVm.play()->telemetry(), QQmlEngine::CppOwnership);
    QQmlEngine::setObjectOwnership(appVm.diagnostics(), QQmlEngine::CppOwnership);
    QQmlEngine::setObjectOwnership(appVm.updates(), QQmlEngine::CppOwnership);
    qmlRegisterSingletonInstance("Dish.Chrome", 1, 0, "App", &appVm);
}

void wireWindowChrome(
    QQmlApplicationEngine& engine, dish::qml::AppViewModel& appVm, ChromeBridges bridges,
    dish::AppModel& model,
    const std::shared_ptr<std::unique_ptr<dish::chrome::FramelessWindowChrome>>& chromeHolder) {
    QObject::connect(
        &engine, &QQmlApplicationEngine::objectCreated, &appVm,
        [bridges, &model, chromeHolder](QObject* obj, const QUrl&) {
            auto* window = qobject_cast<QQuickWindow*>(obj);
            if (window == nullptr) { return; }
            if (window->handle() == nullptr) { window->create(); }
            if (*chromeHolder != nullptr && qApp != nullptr) {
                qApp->removeNativeEventFilter(chromeHolder->get());
            }
            *chromeHolder = std::make_unique<dish::chrome::FramelessWindowChrome>(window);
            auto* chrome = chromeHolder->get();
            if (qApp != nullptr) { qApp->installNativeEventFilter(chrome); }
            if (bridges.chrome != nullptr) { bridges.chrome->setChrome(chrome); }
            const bool contrast = dish::ui::contrastThemeActive();
            const bool startupDark = dish::ui::activeAppearance() == dish::ui::Appearance::Dark;
            chrome->applyWindowChromeStyle(startupDark, contrast);
            if (bridges.chrome != nullptr) {
                bridges.chrome->setMicaActive(false);
                bridges.chrome->setDark(startupDark);
            }
            if (bridges.theme != nullptr) { bridges.theme->refresh(); }
            if (window->handle() != nullptr) {
                void* const hwnd = reinterpret_cast<void*>(window->winId());
                model.taskbar()->attachWindow(hwnd);
                if (model.mediaSupervisor() != nullptr) {
                    model.mediaSupervisor()->attachSmtcWindow(hwnd);
                }
            }
        },
        Qt::DirectConnection);
}

void wireViewModelSinks(
    dish::qml::AppViewModel& appVm, ChromeBridges bridges,
    const std::shared_ptr<std::unique_ptr<dish::chrome::FramelessWindowChrome>>& chromeHolder) {
    appVm.setExternalOpenSink([](const QString& url) { return dish::ui::openExternalUrl(url); });

    appVm.settings()->setThemeAppliedSink([bridges, chromeHolder](bool dark) {
        const bool contrast = dish::ui::contrastThemeActive();
        if (bridges.theme != nullptr) { bridges.theme->refresh(); }
        if (bridges.tokens != nullptr) { bridges.tokens->refreshArtColors(); }
        if (bridges.chrome != nullptr) {
            bridges.chrome->setDark(dark);
            bridges.chrome->setMicaActive(false);
        }
        if (chromeHolder != nullptr && *chromeHolder != nullptr) {
            (*chromeHolder)->applyWindowChromeStyle(dark, contrast);
        }
    });

    if (bridges.tokens != nullptr) {
        bridges.tokens->setUserScale(appVm.uiScale());
        QObject::connect(
            &appVm, &dish::qml::AppViewModel::uiScaleChanged, bridges.tokens,
            [tokens = bridges.tokens, &appVm] { tokens->setUserScale(appVm.uiScale()); });
    }
}

} // namespace

int runQmlApp(dish::AppModel& model, const StartupOptions& options) {
    // Dish 1.0 (D-26, D-76): native Windows 11 FluentWinUI3 Quick Controls style,
    // paired with Dish.Kit.Face and D-46 system-colour stand-down under contrast themes.
    QQuickStyle::setStyle(QStringLiteral("FluentWinUI3"));

    // Closing the window is allowed to mean "keep streaming", so the process must outlive it.
    // Main.qml's approveClose() is the one real quit path.
    QGuiApplication::setQuitOnLastWindowClosed(false);

    registerListModelTypes();

    // Declared before the engine so it outlives it.
    dish::qml::AppViewModel appVm(&model);
    ScopedAppInstanceGuard appInstanceGuard(&appVm);
    appVm.setStartInBackground(options.startInBackground);
    appVm.setForceHandheld(options.forceHandheld);
    if (!options.initialDeepLink.isEmpty()) { appVm.setInitialDeepLink(options.initialDeepLink); }
    if (options.singleInstance != nullptr) {
        QObject::connect(options.singleInstance,
                         &dish::source::SingleInstanceGuard::activationRequested, &appVm,
                         &dish::qml::AppViewModel::handleActivation);
    }

    dish::source::input::DesktopInputCapture desktopCapture;
    auto mlModsFromHid = [](std::uint8_t hidMods) noexcept -> std::uint8_t {
        const auto m = static_cast<unsigned int>(hidMods);
        unsigned int out = 0U;
        if ((m & (static_cast<unsigned int>(dish::proto7::kModLShift) |
                  static_cast<unsigned int>(dish::proto7::kModRShift))) != 0U) {
            out |= static_cast<unsigned int>(dish::moonlight::kModShift);
        }
        if ((m & (static_cast<unsigned int>(dish::proto7::kModLCtrl) |
                  static_cast<unsigned int>(dish::proto7::kModRCtrl))) != 0U) {
            out |= static_cast<unsigned int>(dish::moonlight::kModCtrl);
        }
        if ((m & (static_cast<unsigned int>(dish::proto7::kModLAlt) |
                  static_cast<unsigned int>(dish::proto7::kModRAlt))) != 0U) {
            out |= static_cast<unsigned int>(dish::moonlight::kModAlt);
        }
        if ((m & (static_cast<unsigned int>(dish::proto7::kModLMeta) |
                  static_cast<unsigned int>(dish::proto7::kModRMeta))) != 0U) {
            out |= static_cast<unsigned int>(dish::moonlight::kModMeta);
        }
        return static_cast<std::uint8_t>(out);
    };
    auto forwardMlButtons = [](dish::net::MoonlightControlChannel& ctrl, std::uint8_t prevBtns,
                               std::uint8_t nextBtns) noexcept {
        constexpr std::array<std::pair<std::uint8_t, std::uint8_t>, 5> kBtnMap{{
            {dish::proto7::kPtrBtnLeft, dish::moonlight::kMouseBtnLeft},
            {dish::proto7::kPtrBtnRight, dish::moonlight::kMouseBtnRight},
            {dish::proto7::kPtrBtnMiddle, dish::moonlight::kMouseBtnMiddle},
            {dish::proto7::kPtrBtnX1, dish::moonlight::kMouseBtnX1},
            {dish::proto7::kPtrBtnX2, dish::moonlight::kMouseBtnX2},
        }};
        for (const auto& [p7Bit, mlBtn] : kBtnMap) {
            const bool wasDown = (static_cast<unsigned int>(prevBtns) & p7Bit) != 0U;
            const bool isDown = (static_cast<unsigned int>(nextBtns) & p7Bit) != 0U;
            if (wasDown != isDown) { ctrl.sendMouseButton(isDown, mlBtn); }
        }
    };
    auto mlPrevRelBtns = std::make_shared<std::uint8_t>(0U);
    auto mlPrevAbsBtns = std::make_shared<std::uint8_t>(0U);

    desktopCapture.setKeyboardCallback(
        [&model, mlModsFromHid](const dish::proto7::KeyboardEvent& ev) {
            if (auto ctrl = model.moonlight()->activeMediaControlChannel();
                ctrl != nullptr && ctrl->isConnected()) {
                if ((static_cast<unsigned int>(ev.flags) &
                     static_cast<unsigned int>(dish::proto7::kKeyFlagReleaseAll)) != 0U) {
                    ctrl->releaseAllKeys();
                    return;
                }
                const std::uint16_t vk = dish::moonlight::usbHidToWin32Vk(ev.hidUsage);
                if (vk != 0U) {
                    const bool down = (static_cast<unsigned int>(ev.flags) &
                                       static_cast<unsigned int>(dish::proto7::kKeyFlagDown)) != 0U;
                    ctrl->sendKeyboardEvent(down, vk, mlModsFromHid(ev.modifiers), 0U);
                }
                return;
            }
            const auto snap = model.multiStream() != nullptr ? model.multiStream()->playWindowView()
                                                             : dish::composer::PlayWindowView{};
            if (!snap.open || snap.pcId.isEmpty()) { return; }
            if (auto* conn = model.wifi()->get(snap.pcId);
                conn != nullptr && conn->client() != nullptr) {
                conn->client()->sendKeyboard(ev);
            }
        });
    desktopCapture.setPointerRelCallback(
        [&model, forwardMlButtons, mlPrevRelBtns](const dish::proto7::PointerRelEvent& ev) {
            if (auto ctrl = model.moonlight()->activeMediaControlChannel();
                ctrl != nullptr && ctrl->isConnected()) {
                if (ev.dx != 0 || ev.dy != 0) { ctrl->sendMouseMoveRel(ev.dx, ev.dy); }
                if ((static_cast<unsigned int>(ev.flags) &
                     static_cast<unsigned int>(dish::proto7::kPtrRelFlagHasButtons)) != 0U) {
                    forwardMlButtons(*ctrl, *mlPrevRelBtns, ev.buttons);
                    *mlPrevRelBtns = ev.buttons;
                }
                if (ev.wheelV != 0) { ctrl->sendMouseScrollV(ev.wheelV); }
                if (ev.wheelH != 0) { ctrl->sendMouseScrollH(ev.wheelH); }
                return;
            }
            const auto snap = model.multiStream() != nullptr ? model.multiStream()->playWindowView()
                                                             : dish::composer::PlayWindowView{};
            if (!snap.open || snap.pcId.isEmpty()) { return; }
            if (auto* conn = model.wifi()->get(snap.pcId);
                conn != nullptr && conn->client() != nullptr) {
                conn->client()->sendPointerRel(ev);
            }
        });
    desktopCapture.setPointerAbsCallback(
        [&model, forwardMlButtons, mlPrevAbsBtns](const dish::proto7::PointerAbsEvent& ev) {
            if (auto ctrl = model.moonlight()->activeMediaControlChannel();
                ctrl != nullptr && ctrl->isConnected()) {
                if ((static_cast<unsigned int>(ev.flags) &
                     static_cast<unsigned int>(dish::proto7::kPtrAbsFlagHasMove)) != 0U) {
                    const auto mx = static_cast<std::int16_t>(
                        std::clamp<int>(static_cast<int>(ev.normX) / 2, 0, 32767));
                    const auto my = static_cast<std::int16_t>(
                        std::clamp<int>(static_cast<int>(ev.normY) / 2, 0, 32767));
                    ctrl->sendMouseMoveAbs(mx, my, 32767, 32767);
                }
                if ((static_cast<unsigned int>(ev.flags) &
                     static_cast<unsigned int>(dish::proto7::kPtrAbsFlagHasButtons)) != 0U) {
                    forwardMlButtons(*ctrl, *mlPrevAbsBtns, ev.buttons);
                    *mlPrevAbsBtns = ev.buttons;
                }
                if ((static_cast<unsigned int>(ev.flags) &
                     static_cast<unsigned int>(dish::proto7::kPtrAbsFlagHasScroll)) != 0U) {
                    if (ev.wheelV != 0) { ctrl->sendMouseScrollV(ev.wheelV); }
                    if (ev.wheelH != 0) { ctrl->sendMouseScrollH(ev.wheelH); }
                }
                return;
            }
            const auto snap = model.multiStream() != nullptr ? model.multiStream()->playWindowView()
                                                             : dish::composer::PlayWindowView{};
            if (!snap.open || snap.pcId.isEmpty()) { return; }
            if (auto* conn = model.wifi()->get(snap.pcId);
                conn != nullptr && conn->client() != nullptr) {
                conn->client()->sendPointerAbs(ev);
            }
        });

    resolveStartupAppearance(model);
    dish::chrome::ChromeBridge chromeBridge;
    dish::chrome::ThemeBridge themeBridge;
    dish::chrome::TokensBridge tokensBridge;
    const ChromeBridges bridges{&chromeBridge, &themeBridge, &tokensBridge};
    registerChromeSingletons(bridges);
    chromeBridge.setMediaSupervisor(model.mediaSupervisor());
    chromeBridge.setMoonlightManager(model.moonlight());
    chromeBridge.setDesktopInputCapture(&desktopCapture);
    QObject::connect(&chromeBridge, &dish::chrome::ChromeBridge::desktopPointerLockedChanged,
                     appVm.play(), &dish::qml::PlayViewModel::setPointerLocked);
    QObject::connect(&chromeBridge, &dish::chrome::ChromeBridge::playModeToggleRequested,
                     appVm.play(), &dish::qml::PlayViewModel::toggleSessionInputMode);
    QObject::connect(appVm.play(), &dish::qml::PlayViewModel::releaseDesktopInputRequested,
                     &chromeBridge, &dish::chrome::ChromeBridge::releaseDesktopKeys);
    registerAppSingleton(appVm);

    auto chromeHolder = std::make_shared<std::unique_ptr<dish::chrome::FramelessWindowChrome>>();
    ScopedWindowChromeGuard chromeGuard(chromeHolder, &chromeBridge, &model);
    ScopedViewModelSinksGuard sinksGuard(&appVm);

    QQmlApplicationEngine engine;
    engine.addImageProvider(QStringLiteral("brand"), new BrandGlyphImageProvider);
    engine.addImageProvider(QStringLiteral("ui"), new UiVectorImageProvider);
    auto artworkCache = std::make_shared<source::library::AppArtworkCache>();
    appVm.setArtworkCache(artworkCache);
    engine.addImageProvider(QStringLiteral("app-art"),
                            new AppArtworkImageProvider(&model, artworkCache));
    wireWindowChrome(engine, appVm, bridges, model, chromeHolder);
    wireViewModelSinks(appVm, bridges, chromeHolder);

    SystemThemeEventFilter themeFilter(bridges, &model, chromeHolder);
    ScopedEventFilterGuard themeFilterGuard(qApp, &themeFilter);
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
    if (auto* hints = QGuiApplication::styleHints()) {
        if (auto* accessibility = hints->accessibility()) {
            QObject::connect(accessibility, &QAccessibilityHints::contrastPreferenceChanged,
                             &themeFilter, [&themeFilter] { themeFilter.syncFromSystem(); });
        }
    }
#endif

    engine.loadFromModule(QStringLiteral("Dish.Chrome"), QStringLiteral("Main"));
    if (engine.rootObjects().isEmpty()) { return 1; }

    return QGuiApplication::exec();
}

} // namespace dish::qml
