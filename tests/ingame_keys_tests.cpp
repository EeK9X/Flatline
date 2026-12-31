// 1.81: in-game shortcuts for the cap and pacing.
#include "check.h"

#include "core/ingame_keys.h"
#include "core/shortcut_defaults.h"

using namespace spikebuster::core;

TEST(CapStepsFromTheCapInUse) {
    auto up = StepCap(117, 138, kCapStepFps);
    CHECK(up.mode == LimiterMode::Manual);
    CHECK_EQ(up.manualFps, 118);
    CHECK_EQ(StepCap(117, 138, -kCapStepFps).manualFps, 116);
    CHECK_EQ(StepCap(0, 138, kCapStepFps).manualFps, 139);    // Off: from the recommended cap.
    CHECK_EQ(StepCap(0, 0, -kCapStepFps).manualFps, 119);     // Display unknown: from 120.
    CHECK_EQ(StepCap(kMinCapFps, 0, -kCapStepFps).manualFps, kMinCapFps);
    CHECK_EQ(StepCap(kMaxCapFps, 0, kCapStepFps).manualFps, kMaxCapFps);
}

TEST(CapToggleKeepsTheUsersNumber) {
    GameRule rule;
    rule.mode = LimiterMode::Manual;
    rule.manualFps = 90;
    auto off = ToggleCap(rule);
    CHECK(off.mode == LimiterMode::Off);
    CHECK_EQ(off.manualFps, 90);
    rule.mode = off.mode;
    auto on = ToggleCap(rule);
    CHECK(on.mode == LimiterMode::Manual);
    CHECK_EQ(on.manualFps, 90);
    GameRule fresh;   // Never capped: the recommended cap.
    CHECK(ToggleCap(fresh).mode == LimiterMode::Recommended);
    GameRule recommended;   // Recommended with an older number of the user's own: back to recommended.
    recommended.mode = LimiterMode::Recommended;
    recommended.manualFps = 60;
    auto recOff = ToggleCap(recommended);
    CHECK(recOff.mode == LimiterMode::Off);
    recommended.mode = recOff.mode;
    recommended.manualFps = recOff.manualFps;
    CHECK(ToggleCap(recommended).mode == LimiterMode::Recommended);
}

TEST(InGameShortcutTextsSayWhatChanged) {
    CHECK_EQ(CapShortcutText(LimiterMode::Manual, 117, false), std::wstring(L"Cap 117 fps · saved for this game"));
    CHECK_EQ(CapShortcutText(LimiterMode::Recommended, 138, false), std::wstring(L"Cap 138 fps (recommended) · saved for this game"));
    CHECK_EQ(CapShortcutText(LimiterMode::Off, 0, true), std::wstring(L"Cap off · saved for this game"));
    CHECK_EQ(CapShortcutText(LimiterMode::Manual, 60, true), std::wstring(L"Cap 60 fps · saved for this game · driver cap: some games need a restart"));
    CHECK_EQ(PacingShortcutText(1, true), std::wstring(L"Pacing: Low latency · saved for this game"));
    CHECK_EQ(PacingShortcutText(2, true), std::wstring(L"Pacing: NVIDIA · saved for this game"));
    CHECK_EQ(PacingShortcutText(-1, true), std::wstring(L"Pacing: Auto · saved for this game"));
    CHECK_EQ(PacingShortcutText(0, false), std::wstring(L"Pacing: Smooth · saved for this game · used with Flatline's own limiter"));
}

TEST(InGameShortcutDefaultsAreFreeKeys) {
    // Two keys each, none taken by Flatline's other shortcuts or by common overlays
    // (ReShade Home, Luma Insert, Materia End, NVIDIA Alt+Z/Alt+R/Alt+F1-F12, AMD Alt+R/Alt+Z, Steam Shift+Tab/F12, Game Bar Win+G).
    const wchar_t* mine[]{kCapUpShortcut, kCapDownShortcut, kCapToggleShortcut, kPacingShortcut};
    const wchar_t* taken[]{kOverlayShortcut, kMotionShortcut, L"Ctrl+Alt+D", L"Ctrl+Alt+N", L"Home", L"Insert", L"End", L"Alt+Z", L"Alt+R", L"Shift+Tab", L"F12", L"Win+G"};
    for (const auto* a : mine) {
        CHECK(std::wstring(a).find(L'+') != std::wstring::npos);
        for (const auto* b : taken) CHECK(ShortcutKey(a) != ShortcutKey(b));
        for (const auto* b : mine) if (a != b) CHECK(ShortcutKey(a) != ShortcutKey(b));
    }
}

TEST(OnlyWholeFunctionKeyNamesAreShortcuts) {
    CHECK_EQ(FunctionKeyNumber(L"f1"), 1);
    CHECK_EQ(FunctionKeyNumber(L"f12"), 12);
    CHECK_EQ(FunctionKeyNumber(L"f24"), 24);
    for (const wchar_t* wrong : {L"f1x", L"f", L"f0", L"f25", L"fx1", L"f 1", L"f-1", L"f111", L"g1", L""}) CHECK_EQ(FunctionKeyNumber(wrong), 0);
}
