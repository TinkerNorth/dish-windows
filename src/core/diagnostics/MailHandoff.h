// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Diagnostics by email (docs/controller-db.md section 8,
// docs/diagnostics-bundle.md "The mail"): pure constants and Simple MAPI
// fallback decision. URL encoding, timestamps, and Win32 calls live in
// source/system/DiagnosticsHandoff.

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

namespace dish::diagnostics {

inline constexpr std::string_view kSupportAddress = "support@tinkernorth.com";
inline constexpr std::string_view kAppName = "dish-windows";
inline constexpr std::string_view kAppDisplayName = "Dish for Windows";

// Simple MAPI's own answers (mapi.h): success, the person closed the compose window, and the
// codes a machine with no MAPI mail client gives.
inline constexpr unsigned long kMapiSuccess = 0;
inline constexpr unsigned long kMapiUserAbort = 1;

// RevealFolder follows a hand-off that went: a MAPI provider may still leave the attachment out,
// and the new Outlook and the Mail app answer no Simple MAPI at all.
enum class MailStep : std::uint8_t { RevealFolder, OpenMailtoAndRevealFolder };

// `mapiAnswer` is nullopt when no MAPI entry point could be loaded at all. A closed compose
// window is the person's answer, not a missing client, so it does not fall back.
inline MailStep nextStepAfterMapi(std::optional<unsigned long> mapiAnswer) {
    if (!mapiAnswer.has_value()) { return MailStep::OpenMailtoAndRevealFolder; }
    const bool handedOver = *mapiAnswer == kMapiSuccess || *mapiAnswer == kMapiUserAbort;
    return handedOver ? MailStep::RevealFolder : MailStep::OpenMailtoAndRevealFolder;
}

// A mailto: link a shell can open: past `maxLength` the body is cut at a whole character,
// because mail clients and the shell refuse longer links and a cut one still has its subject.
inline constexpr std::size_t kMailtoMaxLength = 2000;

} // namespace dish::diagnostics
