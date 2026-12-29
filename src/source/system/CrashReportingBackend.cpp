// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/system/CrashReportingBackend.h"

#include "core/diagnostics/CrashRearmHook.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QLoggingCategory>
#include <QStandardPaths>

#include <cstddef>
#include <cstdlib>
#include <utility>

// Injected by CMake. The fallback keeps this translation unit compilable on its
// own, which is the state the unit tests build it in: an empty DSN, so a test
// run can never transmit.
#ifndef DISH_SENTRY_DSN
#define DISH_SENTRY_DSN ""
#endif
#ifndef DISH_SENTRY_RELEASE
#define DISH_SENTRY_RELEASE "dish-windows@unknown"
#endif

#ifdef DISH_HAS_SENTRY
#include <sentry.h>
#endif

namespace dish::composer {

namespace {
Q_LOGGING_CATEGORY(lcCrash, "dish.crash")

// $SENTRY_DSN, or empty when unset: the escape hatch for pointing a local build
// at a scratch project. Read through _dupenv_s because MSVC builds this with
// warnings as errors and rejects std::getenv outright.
std::string envDsn() {
#ifdef _MSC_VER
    char* raw = nullptr;
    std::size_t len = 0;
    if (_dupenv_s(&raw, &len, "SENTRY_DSN") != 0 || raw == nullptr) { return {}; }
    std::string value(raw);
    std::free(raw);
    return value;
#else
    const char* raw = std::getenv("SENTRY_DSN");
    return raw != nullptr ? std::string(raw) : std::string();
#endif
}

// AppLocalDataLocation is per-user and writable; on Windows that is
// %LOCALAPPDATA%\<org>\<app>, beside where Qt already keeps settings.
// Created eagerly because sentry_init on a missing directory just fails.
std::string defaultDatabaseDir() {
    const QString base = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    if (base.isEmpty()) { return {}; }
    const QString dir = base + QStringLiteral("/sentry");
    QDir().mkpath(dir);
    return dir.toStdString();
}
} // namespace

bool sentrySdkAvailable() {
#ifdef DISH_HAS_SENTRY
    return true;
#else
    return false;
#endif
}

const char* compiledSentryDsn() { return DISH_SENTRY_DSN; }

const char* sentryEnvironment() {
    return compiledSentryDsn()[0] != '\0' ? "production" : "development";
}

bool shouldArmSentry(const char* compiledDsn, const char* envOverride, bool userEnabled) {
    // The switch is checked first and is never bypassed. $SENTRY_DSN lets a
    // developer aim a build at a scratch project; it is not a way to report
    // from a machine whose owner turned this off.
    if (!userEnabled) { return false; }
    const bool haveCompiled = compiledDsn != nullptr && compiledDsn[0] != '\0';
    const bool haveOverride = envOverride != nullptr && envOverride[0] != '\0';
    return haveCompiled || haveOverride;
}

SentryCrashReportingBackend::SentryCrashReportingBackend(std::string databaseDir)
    : databaseDir_(std::move(databaseDir)) {}

void SentryCrashReportingBackend::disarm() noexcept {
    if (!active_) { return; }
    active_ = false;
#ifdef DISH_HAS_SENTRY
    // Consent first: crashpad's handler and its database outlive sentry_close
    // on Windows, and the database's upload switch is what the handler reads
    // at the next crash. Revoking it is what stops that report, not the close.
    sentry_user_consent_revoke();
    // Then flush what is already queued and close. An opt-out must not strand
    // a report the user has just declined to send.
    sentry_close();
#endif
}

SentryCrashReportingBackend::~SentryCrashReportingBackend() { disarm(); }

#ifdef DISH_HAS_SENTRY
namespace {

// Ownership passes to sentry_init, which takes the options whether or not it succeeds. File-local
// rather than a member, so the header still names no sentry type: it is included from dish_core,
// which builds with and without the SDK.
sentry_options_t* buildSentryOptions(const std::string& databaseDir) {
    sentry_options_t* options = sentry_options_new();

    // Leave the DSN unset when only $SENTRY_DSN is present: the SDK reads the environment itself,
    // and an empty string here would override it.
    if (compiledSentryDsn()[0] != '\0') { sentry_options_set_dsn(options, compiledSentryDsn()); }

    const std::string dir = databaseDir.empty() ? defaultDatabaseDir() : databaseDir;
    sentry_options_set_database_path(options, dir.c_str());
    sentry_options_set_release(options, DISH_SENTRY_RELEASE);
    sentry_options_set_environment(options, sentryEnvironment());
    sentry_options_set_debug(options, 0);

    // Uploads ride the user's consent, kept in the SDK's database where the
    // out-of-process crashpad handler reads it: given at arm, revoked at
    // disarm, so an opt-out mid-session stops the very next report even though
    // crashpad's own handlers stay installed after sentry_close.
    sentry_options_set_require_user_consent(options, 1);

    // Named explicitly rather than left to the SDK's own lookup. The crashpad backend runs an
    // out-of-process handler, and the default search is relative to the working directory, which
    // Dish does not control when it is launched from a shortcut or by the updater. Beside the
    // executable is where CMake stages it and where the installer and portable bundle put it.
    const QString handler = QDir(QCoreApplication::applicationDirPath())
                                .filePath(QStringLiteral("crashpad_handler.exe"));
    if (QFileInfo::exists(handler)) {
        sentry_options_set_handler_path(options, handler.toUtf8().constData());
    } else {
        // Better a loud log than a build that looks armed and captures nothing.
        qCWarning(lcCrash) << "crashpad_handler.exe missing beside the executable;"
                           << "crashes will not be captured";
    }

    // Defaults to on, and would report every launch and quit of a desktop app. The crash is the
    // payload; the rest is telemetry nobody agreed to when they left a switch labelled "crash
    // reports" alone.
    sentry_options_set_auto_session_tracking(options, 0);

    // No sentry_options_set_send_default_pii() call on purpose: in sentry-native that setter exists
    // only under SENTRY_PLATFORM_NX, and its own documentation states that not sending PII is
    // already the default everywhere. Calling it would not compile on Windows.
    return options;
}

} // namespace
#endif

void SentryCrashReportingBackend::setEnabled(bool enabled) {
    if (!enabled) {
        const bool wasArmed = active_;
        disarm();
        if (wasArmed) { qCInfo(lcCrash) << "crash reporting disarmed"; }
        return;
    }
    if (active_) { return; }
    arm();
}

void SentryCrashReportingBackend::arm() {
    const std::string envOverride = envDsn();
    if (!shouldArmSentry(compiledSentryDsn(), envOverride.c_str(), true)) {
        // The common case for anything but a release build, and not a problem: the local crash.dmp
        // and crash.log are still written either way.
        qCInfo(lcCrash) << "crash reporting requested but this build carries no DSN;"
                        << "local crash files are still written";
        return;
    }

#ifdef DISH_HAS_SENTRY
    if (sentry_init(buildSentryOptions(databaseDir_)) == 0) {
        active_ = true;
        sentry_user_consent_give();
        // sentry_init put crashpad's filter on top of the local handler's and
        // crashpad never calls on; the handler goes back on top, chaining to it,
        // so crash.dmp and crash.log are written whether or not a report goes.
        dish::crash::rearmAfterSdkInit();
        qCInfo(lcCrash) << "crash reporting armed (" << sentryEnvironment() << ")";
        return;
    }
    qCWarning(lcCrash) << "sentry_init failed; local crash files are still written";
#endif
}

} // namespace dish::composer
