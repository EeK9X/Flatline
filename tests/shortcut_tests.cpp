// Default shortcuts (1.63) and how saved ones move to them (core/shortcut_defaults.h).
#include "check.h"

#include "core/shortcut_defaults.h"

using namespace spikebuster::core;

TEST(DefaultShortcutsAreTwoKeys) {
    CHECK_EQ(std::wstring(kOverlayShortcut), std::wstring(L"Alt+F"));
    CHECK_EQ(std::wstring(kMotionShortcut), std::wstring(L"Alt+M"));
    CHECK(ShortcutKey(kOverlayShortcut) != ShortcutKey(kMotionShortcut));
}

TEST(ShortcutSpellingDoesNotMatter) {
    CHECK_EQ(ShortcutKey(L" Ctrl + Alt + R "), ShortcutKey(L"ctrl+alt+r"));
    CHECK(ShortcutKey(L"Ctrl+Alt+R") != ShortcutKey(L"Ctrl+Alt+M"));
}

TEST(OldDefaultShortcutsMoveToTheNewOnes) {
    // Saved by 1.61 or older (no shortcutDefaults key: 0) and never changed.
    CHECK_EQ(UpgradeShortcut(L"Ctrl+Alt+R", 0, kOverlayShortcut161, kOverlayShortcut, {L"Ctrl+Alt+D", L"Ctrl+Alt+N", L"Ctrl+Alt+M"}), std::wstring(L"Alt+F"));
    CHECK_EQ(UpgradeShortcut(L"ctrl + alt + m", 0, kMotionShortcut161, kMotionShortcut, {L"Ctrl+Alt+D", L"Ctrl+Alt+N", L"Alt+F"}), std::wstring(L"Alt+M"));
}

TEST(ChosenShortcutsStay) {
    // The user's own keys, also a blank (shortcut off).
    CHECK_EQ(UpgradeShortcut(L"Ctrl+Shift+F11", 0, kOverlayShortcut161, kOverlayShortcut, {}), std::wstring(L"Ctrl+Shift+F11"));
    CHECK_EQ(UpgradeShortcut(L"", 0, kOverlayShortcut161, kOverlayShortcut, {}), std::wstring());
    // Picked again after 1.63: the old keys are then a choice.
    CHECK_EQ(UpgradeShortcut(L"Ctrl+Alt+R", kShortcutDefaultsVersion, kOverlayShortcut161, kOverlayShortcut, {}), std::wstring(L"Ctrl+Alt+R"));
}

TEST(NewDefaultIsNotTakenFromAnotherShortcut) {
    // The report shortcut was set to Alt+F by the user: the overlay keeps its old keys.
    CHECK_EQ(UpgradeShortcut(L"Ctrl+Alt+R", 0, kOverlayShortcut161, kOverlayShortcut, {L"alt+f", L"Ctrl+Alt+N"}), std::wstring(L"Ctrl+Alt+R"));
    CHECK_EQ(UpgradeShortcut(L"Ctrl+Alt+M", 0, kMotionShortcut161, kMotionShortcut, {L"Ctrl+Alt+D", L"Alt + M"}), std::wstring(L"Ctrl+Alt+M"));
}

TEST(OpenShortcutIsNotTakenFromAnotherShortcut) {
    CHECK_EQ(NewShortcut(kOpenShortcut, {L"Alt+F", L"Ctrl+Alt+D", L"Ctrl+Alt+N", L"Alt+M", L""}), std::wstring(L"Alt+O"));
    // The user's own shortcut already has those keys: the new one starts empty.
    CHECK_EQ(NewShortcut(kOpenShortcut, {L"Alt+F", L"alt + o"}), std::wstring());
}
