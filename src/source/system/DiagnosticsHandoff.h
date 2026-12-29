// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The Windows end of "Save diagnostics" and "Report a problem"
// (docs/diagnostics-bundle.md, "The mail"): the bundle is written under
// %LOCALAPPDATA%\Dish\diagnostics\, then handed to the person's own mail
// client through Simple MAPI (MAPISendMailW, with the compose window shown so
// nothing is sent until they press Send). When no MAPI client answers (the
// new Outlook and the Mail app are none: MAPISendMailW answers MAPI_E_FAILURE),
// a mailto: link opens with the subject and body. Explorer shows the file after
// either, because a MAPI provider may still leave the attachment out and the
// person then attaches it by hand. Which of the two runs is
// core/diagnostics/MailHandoff.h's decision.
//
// MAPISendMailW blocks until the compose window closes, so it runs on a thread
// of its own and its answer is marshalled back to the main thread. One mail at
// a time; the destructor waits for a compose window still open.

#pragma once

#include "core/diagnostics/MailHandoff.h"

#include <QByteArray>
#include <QDateTime>
#include <QObject>
#include <QString>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <thread>

namespace dish::source {

// "2026-11-19T21:04:11Z" from UTC epoch milliseconds.
std::string isoUtc(std::int64_t epochMs);

// "dish-diagnostics-dish-windows-20261119-210411.json", in the person's local time.
QString bundleFileName(const QDateTime& local);

// RFC 6068 mailto: URI, percent-encoded with QUrl and truncated at a whole Unicode codepoint
// so the encoded URI stays within `maxLength` bytes.
QByteArray mailtoUrl(const QString& to, const QString& subject, const QString& body,
                     std::size_t maxLength = diagnostics::kMailtoMaxLength);

// %LOCALAPPDATA%/Dish/diagnostics, "" when LOCALAPPDATA is unset.
QString diagnosticsFolder();

// Writes the bundle into the folder; the file's full path, or "" when it could not be written.
QString saveDiagnosticsFile(const QString& folder, const QString& fileName,
                            const QByteArray& bundle);

// Explorer, with the file selected.
void revealInExplorer(const QString& filePath);

struct DiagnosticsMail {
    QString to;
    QString subject;
    QString body;
    QString attachmentPath;
};

// What the hand-off calls on the machine: MAPISendMailW (its answer, nullopt when no MAPI entry
// point loads), opening a mailto: link, and Explorer on a file. A test hands it recorders.
struct MailShell {
    std::function<std::optional<unsigned long>(const DiagnosticsMail&)> sendThroughMapi;
    std::function<void(const QByteArray& mailtoUrl)> openMailto;
    std::function<void(const QString& filePath)> reveal;
};

// The real one: mapi32.dll, QDesktopServices, explorer.exe.
MailShell windowsMailShell();

class DiagnosticsHandoff : public QObject {
    Q_OBJECT
  public:
    explicit DiagnosticsHandoff(QObject* parent = nullptr);
    DiagnosticsHandoff(MailShell shell, QObject* parent);
    ~DiagnosticsHandoff() override;

    DiagnosticsHandoff(const DiagnosticsHandoff&) = delete;
    DiagnosticsHandoff& operator=(const DiagnosticsHandoff&) = delete;
    DiagnosticsHandoff(DiagnosticsHandoff&&) = delete;
    DiagnosticsHandoff& operator=(DiagnosticsHandoff&&) = delete;

    // False while a compose window from the last mail is still open.
    bool send(const DiagnosticsMail& mail);

  signals:
    // `viaMailClient` is true when MAPI took it, false when the mailto: fallback ran; Explorer
    // shows the file in both cases, and `fileName` is the file.
    void handedOff(bool viaMailClient, const QString& fileName);

  private:
    void runMapi(const DiagnosticsMail& mail);
    void onMapiAnswered(const DiagnosticsMail& mail, std::optional<unsigned long> answer);
    void openMailtoAndReveal(const DiagnosticsMail& mail);

    const MailShell shell_;
    std::thread worker_;
    std::atomic<bool> busy_{false};
};

} // namespace dish::source
