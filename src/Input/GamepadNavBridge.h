// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Windows Gaming Handheld Mode (D-100) gamepad focus engine and chord bridge.
// Translates controller D-pad/left-stick/A/B/X/Y/LB/RB into Qt UI focus
// navigation, top-bar tab switching, and contextual Button Prompt Bar labels
// matched to the active controller family (Xbox / PlayStation / Nintendo /
// Steam Deck). Strictly bypassed during unobstructed Game Mode streaming so
// zero input is ever intercepted from games!

#pragma once

#include "core/reducer/HandheldMode.h"
#include "core/screen/SessionInputMode.h"

#include <QObject>
#include <QString>

#include <cstdint>

namespace dish::input {

class GamepadNavBridge : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool handheldMode READ handheldMode NOTIFY handheldModeChanged)
    Q_PROPERTY(QString layoutPreference READ layoutPreference WRITE setLayoutPreference NOTIFY
                   layoutPreferenceChanged)
    Q_PROPERTY(QString confirmGlyph READ confirmGlyph NOTIFY promptGlyphsChanged)
    Q_PROPERTY(QString backGlyph READ backGlyph NOTIFY promptGlyphsChanged)
    Q_PROPERTY(QString secondaryGlyph READ secondaryGlyph NOTIFY promptGlyphsChanged)
    Q_PROPERTY(QString tertiaryGlyph READ tertiaryGlyph NOTIFY promptGlyphsChanged)
    Q_PROPERTY(QString prevTabGlyph READ prevTabGlyph NOTIFY promptGlyphsChanged)
    Q_PROPERTY(QString nextTabGlyph READ nextTabGlyph NOTIFY promptGlyphsChanged)

  public:
    explicit GamepadNavBridge(QObject* parent = nullptr);

    bool handheldMode() const noexcept { return handheldMode_; }
    QString layoutPreference() const;
    void setLayoutPreference(const QString& pref);

    // Re-evaluates handheld mode from user preference, CLI flag, DMI product
    // name, attached built-in handheld controller, and display geometry.
    void updateDetection(const reducer::HandheldDetectionInputs& inputs);

    // Updates controller glyph family (Xbox / PlayStation / Nintendo / Steam Deck).
    void setActiveControllerIdentity(int vendorId, int productId);

    // Gates UI navigation: when `streamingUnobstructedGameMode` is true, all
    // UI navigation events are bypassed 100%; ONLY streaming chords
    // (LB+RB+Select+Start, Hold Start 800 ms, Select+Y) are monitored.
    void setStreamingUnobstructedGameMode(bool bypass) noexcept { bypassUiNav_ = bypass; }

    // Feeds one controller state snapshot (called from GUI poll or throttled
    // UI input tick, never blocking SdlInput).
    void processButtons(std::uint16_t xusbButtons, std::int16_t lsX, std::int16_t lsY,
                        std::uint64_t nowUs, std::uint32_t extButtons = 0U);

    QString confirmGlyph() const;
    QString backGlyph() const;
    QString secondaryGlyph() const;
    QString tertiaryGlyph() const;
    QString prevTabGlyph() const;
    QString nextTabGlyph() const;

  signals:
    void handheldModeChanged();
    void layoutPreferenceChanged();
    void promptGlyphsChanged();

    // UI navigation signals consumed by AppShell / HandheldNavBar / pages.
    void navigateUp();
    void navigateDown();
    void navigateLeft();
    void navigateRight();
    void confirmPressed();
    void backPressed();
    void secondaryPressed();
    void tertiaryPressed();
    void previousTabRequested();
    void nextTabRequested();

    // Streaming chord signals (always active, even in Game Mode).
    void commandOverlayChordPressed();
    void modeToggleChordPressed();
    void guideChordPressed();

  private:
    bool handheldMode_ = false;
    bool bypassUiNav_ = false;
    reducer::LayoutPreference pref_ = reducer::LayoutPreference::Auto;
    reducer::HandheldDetectionInputs lastInputs_{};
    reducer::PromptGlyphFamily glyphFamily_ = reducer::PromptGlyphFamily::Xbox;
    reducer::HandheldChordDetector chordDetector_;
    screen::ModeChordDetector modeChordDetector_;
    std::uint16_t prevButtons_ = 0U;
    std::uint64_t lastNavRepeatUs_ = 0ULL;
    int prevStickDir_ = 0; // 0=center, 1=up, 2=down, 3=left, 4=right
};

} // namespace dish::input
