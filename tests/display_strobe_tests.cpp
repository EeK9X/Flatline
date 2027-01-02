// Working with a display's own strobing (core/display_strobe.h): the saved setting, the test
// picture as an eye that follows it sees it, and what the texts promise.
#include "check.h"

#include "core/display_strobe.h"
#include "core/limiter_store.h"
#include "core/motion.h"

#include <cmath>
#include <vector>

using namespace spikebuster::core;

namespace {

bool Has(const std::wstring& text, const wchar_t* part) { return text.find(part) != std::wstring::npos; }

// How many separate lines an eye sees that follows one line of the test picture: the light of
// many refreshes, each lit for `lit` of its time, added up where it lands on the moving eye.
int LinesSeen(const StrobeTestShape& shape, bool lower, double lit) {
    const int middle = shape.step * 4;
    std::vector<double> light(static_cast<size_t>(shape.step) * 8, 0.0);
    constexpr int kParts = 64;
    for (long long refresh = 0; refresh < 8; ++refresh)
        for (int part = 0; part < kParts; ++part) {
            const double eye = (static_cast<double>(refresh) + (part + 0.5) / kParts * lit) * shape.step;
            const double left = static_cast<double>(StrobeTestAt(shape, lower, refresh)) - eye + middle;
            for (int x = 0; x < shape.line; ++x) light[static_cast<size_t>(std::floor(left + x + 0.5))] += 1;
        }
    double most = 0;
    for (double v : light) most = std::max(most, v);
    int lines = 0;
    bool in = false;
    for (double v : light) {
        const bool lit2 = v > most * 0.25;
        if (lit2 && !in) ++lines;
        in = lit2;
    }
    return lines;
}

} // namespace

TEST(TheTestPictureTellsAFlashingDisplayFromOneThatDoesNot) {
    for (const int width : {1920, 2560, 3840})
        for (const double hz : {60.0, 100.0, 120.0, 144.0, 240.0, 360.0}) {
            const auto shape = StrobeTestFor(width, hz);
            CHECK(shape.line >= 1);
            CHECK(shape.spacing >= shape.step * 8);   // Neighbors never look like a pair.
            for (const double lit : {0.05, 0.25, 0.5}) {   // A backlight at 1 ms or so, Pulsar's quarter, black frames' half.
                CHECK_EQ(LinesSeen(shape, false, lit), 1);
                CHECK_EQ(LinesSeen(shape, true, lit), 2);
            }
            CHECK_EQ(LinesSeen(shape, true, 1.0), 1);   // Lit all the time: one wide line.
        }
}

TEST(DisplayStrobingIsSavedPerDisplay) {
    const std::wstring one = WithDisplayStrobe(L"", L"GSM5B09", {DisplayStrobeKind::Backlight, 120});
    CHECK_EQ(one, std::wstring(L"GSM5B09:1:120"));
    const std::wstring two = WithDisplayStrobe(one, L"AUS27F1", {DisplayStrobeKind::Pulsar, 360});
    CHECK(DisplayStrobeFor(two, L"GSM5B09").kind == DisplayStrobeKind::Backlight);
    CHECK(DisplayStrobeFor(two, L"AUS27F1").kind == DisplayStrobeKind::Pulsar);
    CHECK_EQ(DisplayStrobeFor(two, L"AUS27F1").hz, 360);
    CHECK(DisplayStrobeFor(two, L"SAM7346").kind == DisplayStrobeKind::None);
    CHECK_EQ(WithDisplayStrobe(two, L"GSM5B09", {}), std::wstring(L"AUS27F1:2:360"));   // Taken out again.
    // Changed by hand, or from another version: what makes no sense is left out.
    for (const wchar_t* bad : {L"GSM5B09", L"GSM5B09:9:120", L"GSM5B09:1:", L"GSM5B09:1:-5", L"GSM5B09:1:99999999999", L":1:120", L"G\\B:1:120", L",,:,"})
        CHECK(DisplayStrobeFor(bad, L"GSM5B09").kind == DisplayStrobeKind::None);
    CHECK_EQ(DisplayModelCode(L"MONITOR\\GSM5B09\\{4d36e96e-e325-11ce-bfc1-08002be10318}\\0001"), std::wstring(L"GSM5B09"));
    CHECK_EQ(DisplayModelCode(L"MONITOR\\Default_Monitor\\{4d36e96e}\\0000"), std::wstring(L"Default_Monitor"));
    CHECK(DisplayModelCode(L"").empty() && DisplayModelCode(L"MONITOR").empty() && DisplayModelCode(L"MONITOR\\a b\\c").empty());
}

TEST(TheDllNeverDarkensAnythingForADisplayThatFlashes) {
    // Two kinds of flashing at once double or darken the picture: Flatline adds pictures only, or nothing.
    CHECK(DisplayStrobePresents(DisplayStrobeKind::Backlight) == MotionMode::Steady);
    CHECK(DisplayStrobePresents(DisplayStrobeKind::BlackFrames) == MotionMode::Steady);
    CHECK(DisplayStrobePresents(DisplayStrobeKind::Pulsar) == MotionMode::Off);
    CHECK(DisplayStrobePresents(DisplayStrobeKind::None) == MotionMode::Off);
    CHECK(!MotionStrobes(MotionMode::Display));
    CHECK(!MotionStrobeAllowed(true, true, MotionMode::Display));
    const auto rate = PickMotionRate(MotionMode::Display, 60, 0, 0, true);   // One picture per refresh, on a 60 Hz TV too.
    CHECK_EQ(rate.contentMilliHz, 60000);
    CHECK_EQ(rate.displayHz, 0);
}

TEST(TheDisplayModeIsKeptWithTheGame) {
    GameRule rule;
    rule.motionMode = static_cast<int>(MotionMode::Display);
    CHECK(Has(WriteAppProfile(L"game.exe", rule), L"motion=display-strobing"));
    GameRule read;
    std::wstring exe;
    CHECK(ReadAppProfile(WriteAppProfile(L"game.exe", rule), exe, read));
    CHECK_EQ(read.motionMode, static_cast<int>(MotionMode::Display));
}

TEST(SaysWhenSteadyMotionIsTheBetterChoice) {
    // A 144 Hz TV whose black frames work at 60 Hz: 8.3 ms and half the light, against 6.9 ms and all of it.
    CHECK(SteadyAsSharpAsBlackFrames(60, 144));
    CHECK(SteadyAsSharpAsBlackFrames(240, 480));
    CHECK(!SteadyAsSharpAsBlackFrames(120, 144));   // A TV with black frames at 120 Hz: 4.2 ms.
    const auto tv = DisplayStrobeSetupText(DisplayStrobeKind::BlackFrames, 60, 144);
    CHECK(Has(tv, L"Steady Motion at 144 Hz is about as sharp here, without the flicker"));
    CHECK(Has(tv, L"epilepsy"));
    CHECK(!Has(DisplayStrobeSetupText(DisplayStrobeKind::Backlight, 120, 240), L"Steady Motion"));
    CHECK(Has(DisplayStrobeSetupText(DisplayStrobeKind::Pulsar, 360, 360), L"turn G-SYNC on"));
    CHECK(Has(DisplayStrobeSetupText(DisplayStrobeKind::Pulsar, 360, 360), L"For 60 fps games, use ULMB2 60 Hz instead"));
    CHECK(Has(DisplayStrobeSetupText(DisplayStrobeKind::Backlight, 120, 240), L"Turn G-SYNC, FreeSync or Adaptive Sync off"));
}

TEST(PulsarSaysWhenTheGameLeavesItsRange) {
    CHECK(Has(PulsarStatusText(0, 360), L"Ready"));
    CHECK(Has(PulsarStatusText(212, 360), L"On. The game draws 212 fps"));
    CHECK(Has(PulsarStatusText(78, 360), L"turns off below 90. Lower the game's settings"));
    CHECK(Has(PulsarStatusText(60, 360), L"turns off below 90. For 60 fps games"));   // Lower settings don't help a game locked to 60.
    CHECK(Has(PulsarStatusText(360, 360), L"frame rate limit"));
    CHECK(Has(PulsarStatusText(342, 360), L"On."));   // NVIDIA's recommended cap at 360 Hz is lower still.
    CHECK(Has(PulsarDriverText(true, true), L"turn this game off in G-SYNC > Flicker fix"));
    CHECK(Has(PulsarDriverText(true, false), L"stays on for this game"));
    CHECK(Has(PulsarDriverText(false, false), L"needs an NVIDIA graphics card"));
}

TEST(SaysWhenTheDisplayRunsAtAnotherRateThanTested) {
    CHECK(DisplayStrobeRateNote({DisplayStrobeKind::Backlight, 120}, 119.98).empty());
    CHECK(Has(DisplayStrobeRateNote({DisplayStrobeKind::Backlight, 120}, 240), L"runs at 240 Hz now and was tested at 120 Hz"));
    CHECK(DisplayStrobeRateNote({DisplayStrobeKind::Pulsar, 360}, 240).empty());   // It follows the game.
    CHECK(Has(DisplayStrobeLine({}), L"not set up"));
    CHECK(Has(DisplayStrobeLine({DisplayStrobeKind::Backlight, 120}), L"flashing backlight, tested at 120 Hz"));
}
