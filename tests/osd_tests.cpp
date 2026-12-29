#include "check.h"

#include "core/frame_analysis.h"
#include "core/osd.h"
#include "core/osd_share.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <set>
#include <utility>

using namespace spikebuster::core;

TEST(OsdIsRaisedOnlyWhenSomethingCoversIt) {
    // 1.84: EeK's report: a raise once a second gave about one slip a second in motion clarity's window.
    CHECK(!OsdNeedsRaise(false, true, true, 5000));   // On top already: left alone, however long since.
    CHECK(OsdNeedsRaise(false, true, false, 1000));   // Covered by another window: raised, at most once a second.
    CHECK(!OsdNeedsRaise(false, true, false, 999));
    CHECK(OsdNeedsRaise(true, true, true, 0));        // Moved.
    CHECK(OsdNeedsRaise(false, false, true, 0));      // Shown again.
}

TEST(OsdShareHandsOverWholePicturesOnly) {
    // 1.85: the overlay drawn inside motion clarity's picture (core/osd_share.h).
    std::vector<uint8_t> section(sizeof(OsdShareHeader) + 4 * 3 * 4, 0);
    void* base = section.data();
    OsdPicture out;
    std::vector<uint32_t> got;
    CHECK_EQ(OsdShareRead(base, 0, out, got), 0u);   // Nothing written yet.
    const std::vector<uint32_t> pixels = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
    const uint32_t first = OsdShareWrite(base, OsdPicture{100, 50, 4, 3, true}, pixels.data());
    CHECK(first != 0 && (first & 1u) == 0);
    CHECK_EQ(OsdShareRead(base, 0, out, got), first);
    CHECK(out.visible && out.left == 100 && out.top == 50 && out.width == 4 && out.height == 3);
    CHECK(got == pixels);
    CHECK_EQ(OsdShareRead(base, first, out, got), 0u);   // Unchanged since the last copy.
    // Being written (odd): not taken.
    auto* h = static_cast<OsdShareHeader*>(base);
    h->seq = first + 1;
    CHECK_EQ(OsdShareRead(base, first, out, got), 0u);
    // A writer that died mid-way doesn't stop the next one.
    const uint32_t hidden = OsdShareWrite(base, OsdPicture{100, 50, 4, 3, false}, nullptr);
    CHECK(hidden > first && (hidden & 1u) == 0);
    CHECK_EQ(OsdShareRead(base, first, out, got), hidden);
    CHECK(!out.visible);
    // Too large: written as hidden, never past the section.
    const uint32_t big = OsdShareWrite(base, OsdPicture{0, 0, kOsdShareMaxSide + 1, 2, true}, pixels.data());
    CHECK_EQ(OsdShareRead(base, hidden, out, got), big);
    CHECK(!out.visible);
}

TEST(OsdWindowHidesOnlyOnceMotionClarityTookAPictureOfThisSession) {
    CHECK(!OsdSharedPictureShown(0, 10, 14));     // Not drawn (not running, or it doesn't fit).
    CHECK(OsdSharedPictureShown(10, 10, 14));     // The first one, while newer ones wait for the next refresh.
    CHECK(OsdSharedPictureShown(14, 10, 14));
    CHECK(!OsdSharedPictureShown(8, 10, 14));     // From before the app opened the section again.
    CHECK(OsdSharedPictureShown(2, 0xFFFFFFFEu, 4));   // Across the wrap.
}

TEST(OsdIsDrawnInsideMotionClarityOnlyWhenItFits) {
    const OsdPicture p{3780, 40, 300, 200, true};
    CHECK(OsdPictureFits(p, 0, 0, 3840, 2160) == false);   // Runs off the right edge.
    CHECK(OsdPictureFits(OsdPicture{3500, 40, 300, 200, true}, 0, 0, 3840, 2160));
    CHECK(!OsdPictureFits(OsdPicture{-10, 40, 300, 200, true}, 0, 0, 3840, 2160));   // A windowed game: overlay outside it.
    CHECK(!OsdPictureFits(OsdPicture{0, 0, 0, 200, true}, 0, 0, 3840, 2160));
}

TEST(OsdDefaultsAreTheShortSet) {
    CHECK(OsdShows(kOsdDefaultItems, OsdItem::Fps));
    CHECK(OsdShows(kOsdDefaultItems, OsdItem::Graph));
    CHECK(!OsdShows(kOsdDefaultItems, OsdItem::Cap));
    CHECK(!OsdShows(kOsdDefaultItems, OsdItem::Render));
    CHECK(!OsdShows(kOsdDefaultItems, OsdItem::Path));
    CHECK_EQ(kOsdAllItems, (OsdMask(1) << kOsdItemCount) - 1);
    CHECK(OsdShows(kOsdAllItems, OsdItem::Latency));
    CHECK(!OsdShows(kOsdDefaultItems, OsdItem::Latency));
    CHECK(!OsdShows(kOsdDefaultItems, OsdItem::GpuPower));
    for (int i = 0; i < kOsdItemCount; ++i) CHECK(OsdItemName(static_cast<OsdItem>(i))[0] != 0);
}

TEST(OsdGroupsListEveryItemOnce) {
    std::vector<int> seen(kOsdItemCount, 0);
    for (auto group : {OsdGroup::Frames, OsdGroup::Gpu, OsdGroup::Cpu, OsdGroup::Game, OsdGroup::Status})
        for (auto item : OsdGroupItems(group)) ++seen[static_cast<size_t>(item)];
    for (int count : seen) CHECK_EQ(count, 1);
    CHECK((kOsdRiskyItems & kOsdGpuItems) == kOsdRiskyItems);
}

TEST(GraphKeepsTheLongestFramePerColumn) {
    // 10 columns over 10 seconds; a 40 ms spike among 8 ms frames in the same column survives.
    std::vector<GraphSample> samples{{0.1, 8.0}, {0.2, 40.0}, {0.3, 8.0}, {9.95, 9.0}, {11.0, 99.0}};
    const auto columns = MaxPerColumn(samples, 10.0, 10);
    CHECK_EQ(columns.size(), size_t(10));
    CHECK_EQ(columns[9], 40.0);       // Newest at the right.
    CHECK_EQ(columns[0], 9.0);        // Oldest at the left.
    CHECK_EQ(columns[5], -1.0);       // No frame there.
}

TEST(GraphRangeIsTwiceTheTarget) {
    CHECK(std::abs(GraphTopMs(138, 0) - 2000.0 / 138) < 1e-9);
    CHECK(std::abs(GraphTopMs(0, 8.0) - 16.0) < 1e-9);
    CHECK(std::abs(GraphTopMs(0, 0) - 2000.0 / 60) < 1e-9);
}

TEST(GraphMakesRoomForAGameBelowItsCap) {
    CHECK(std::abs(GraphTargetMs(138, 11.1) - 1000.0 / 138) < 1e-9);   // The dashed line stays at the cap.
    CHECK(std::abs(GraphTopMs(138, 11.1) - 22.2) < 1e-9);
    for (const double median : {1.0, 1.6, 2.0, 7.25, 16.7}) CHECK(GraphTopMs(0, median) > SpikeLimitMs(median));   // The Stutter line fits.
}

namespace {
std::vector<GraphSample> Frames(size_t count, double ms, double ageOfLast) {
    std::vector<GraphSample> out;
    for (size_t i = 0; i < count; ++i) out.push_back({ageOfLast + static_cast<double>(count - 1 - i) * ms / 1000.0, ms});
    return out;
}
}

// A 138 fps cap and a steady 80 fps turned the whole graph yellow: each frame was held against the cap (up to 2.13).
TEST(SteadyFramesBelowTheCapAreNoStutters) {
    CHECK(StutterSamples(Frames(400, 12.5, 0)).empty());
    // From 138 to 80 fps: only the first frames of the slower scene are late, until it is the normal pace.
    auto samples = Frames(300, 7.25, 5.0);
    for (const auto& s : Frames(400, 12.5, 0)) samples.push_back(s);
    CHECK(StutterSamples(samples).size() <= 61);
}

TEST(GraphStuttersFollowTheAnalyzersSpikeRule) {
    auto samples = Frames(200, 7.25, 1.0);
    samples[50].ms = 10.8;    // Under 1.5 times the frames around it.
    samples[100].ms = 11.0;   // Over it.
    samples[150].ms = 2500;   // A pause, not a stutter.
    const auto stutters = StutterSamples(samples);
    CHECK_EQ(stutters.size(), size_t{1});
    if (!stutters.empty()) CHECK_EQ(stutters[0].ms, 11.0);
    // 500 fps: 3.5 ms is over 1.5 times 2 ms, but not 2 ms late.
    samples = Frames(200, 2.0, 0);
    samples[100].ms = 3.5;
    CHECK(StutterSamples(samples).empty());
    samples[100].ms = 4.1;
    CHECK_EQ(StutterSamples(samples).size(), size_t{1});
    CHECK(std::abs(SpikeLimitMs(7.25) - 10.875) < 1e-9);
    CHECK(std::abs(SpikeLimitMs(2.0) - 4.0) < 1e-9);
}

TEST(OsdPresetsNest) {
    using namespace spikebuster::core;
    CHECK_EQ(OsdPresetMask(OsdPreset::FpsOnly), OsdBit(OsdItem::Fps));
    CHECK((kOsdPresetStandard & kOsdPresetFpsOnly) == kOsdPresetFpsOnly);
    CHECK((kOsdPresetDetailed & kOsdPresetStandard) == kOsdPresetStandard);
    CHECK((kOsdPresetDetailed & kOsdRiskyItems) == 0u);
    CHECK(OsdShows(kOsdDefaultItems, OsdItem::FrameTime));
    CHECK((OsdGroupAllMask(OsdGroup::Gpu) & kOsdRiskyItems) == 0u);
    CHECK(OsdShows(OsdGroupAllMask(OsdGroup::Status), OsdItem::Clock));
    CHECK(!OsdShows(kOsdPresetDetailed, OsdItem::Cap));
}

TEST(OsdMaskMigrationAddsBusiestCore) {
    CHECK(OsdShows(MigrateOsdMask(OsdBit(OsdItem::CpuUsage), 1), OsdItem::CpuMaxCore));
    CHECK(!OsdShows(MigrateOsdMask(OsdBit(OsdItem::CpuUsage), 2), OsdItem::CpuMaxCore));
    CHECK(!OsdShows(MigrateOsdMask(OsdBit(OsdItem::Fps), 1), OsdItem::CpuMaxCore));
    CHECK_EQ(MigrateOsdMask(kOsdPresetStandard | OsdBit(OsdItem::Cap), 1), kOsdPresetStandard);
}

TEST(DeviceNamesAreShort) {
    CHECK_EQ(ShortGpuName(L"NVIDIA GeForce RTX 4090"), std::wstring(L"RTX 4090"));
    CHECK_EQ(ShortCpuName(L"AMD Ryzen 7 9800X3D 8-Core Processor"), std::wstring(L"R7 9800X3D"));
    CHECK_EQ(ShortCpuName(L"Intel(R) Core(TM) i9-14900K"), std::wstring(L"i9-14900K"));
    CHECK_EQ(ShortCpuName(L"Intel(R) Core(TM) i7-8700 CPU @ 3.20GHz"), std::wstring(L"i7-8700"));
    CHECK_EQ(ShortCpuName(L"AMD Ryzen 9 7950X3D 16-Core Processor"), std::wstring(L"R9 7950X3D"));
    CHECK_EQ(ShortCpuName(L"14th Gen Intel(R) Core(TM) i9-14900K"), std::wstring(L"i9-14900K"));
    CHECK_EQ(ShortCpuName(L"Intel(R) Core(TM) Ultra 9 285K"), std::wstring(L"Ultra 9 285K"));
    CHECK_EQ(ShortGpuName(L"Intel(R) Arc(TM) A770 Graphics"), std::wstring(L"Arc A770"));
    CHECK(ShortCpuName(L"").empty());
}

TEST(OsdStyleSlotsFollowPresets) {
    CHECK_EQ(OsdStyleSlot(kOsdPresetFpsOnly), 0);
    CHECK_EQ(OsdStyleSlot(kOsdPresetStandard), 1);
    CHECK_EQ(OsdStyleSlot(kOsdPresetDetailed), 2);
    CHECK_EQ(OsdStyleSlot(kOsdPresetStandard | OsdBit(OsdItem::Clock)), 3);
}

TEST(OsdGroupOrderRoundTripsAndRejectsBadText) {
    const std::array<OsdGroup, kOsdGroupCount> order{OsdGroup::Frames, OsdGroup::Status, OsdGroup::Game, OsdGroup::Cpu, OsdGroup::Gpu};
    CHECK(ParseOsdGroupOrder(FormatOsdGroupOrder(order)) == order);
    CHECK(ParseOsdGroupOrder(L"4,3,1,2") == kOsdDefaultGroupOrder);
    CHECK(ParseOsdGroupOrder(L"4,4,1,2,0") == kOsdDefaultGroupOrder);
    CHECK(ParseOsdGroupOrder(L"x") == kOsdDefaultGroupOrder);
    CHECK(ParseOsdGroupOrder(L"") == kOsdDefaultGroupOrder);
}

TEST(PixelOrbitVisitsEverySquarePositionInOnePixelSteps) {
    // Ported from CapFrameX OsdPixelOrbitTest (MIT).
    for (int radius : {1, 6, 7}) {
        const int positions = (radius + 1) * (radius + 1);
        std::set<std::pair<int, int>> seen;
        PixelOffset last{};
        for (int step = 0; step < positions; ++step) {
            const auto p = PixelOrbitOffset(180, radius, static_cast<uint64_t>(step) * 180'000u);
            CHECK(p.x >= 0 && p.x <= radius && p.y >= 0 && p.y <= radius);
            if (step) CHECK_EQ(std::abs(p.x - last.x) + std::abs(p.y - last.y), 1);
            seen.insert({p.x, p.y});
            last = p;
        }
        CHECK_EQ(static_cast<int>(seen.size()), positions);
        const auto again = PixelOrbitOffset(180, radius, static_cast<uint64_t>(positions) * 180'000u);
        CHECK(again.x == 0 && again.y == 0);
    }
    CHECK_EQ(PixelOrbitOffset(60, 6, 59'999).x, 0);
    CHECK_EQ(PixelOrbitOffset(60, 6, 60'000).x, 1);
    CHECK_EQ(PixelOrbitOffset(60, 6, 7 * 60'000u).x, 6);
    CHECK_EQ(PixelOrbitOffset(60, 6, 7 * 60'000u).y, 1);
    CHECK_EQ(PixelOrbitOffset(60, 6, 8 * 60'000u).x, 5);
    CHECK_EQ(PixelOrbitOffset(0, 0, 0).x, 0);   // Clamped: no division by zero.
}

TEST(OverlayRatesAndThemes) {
    CHECK_EQ(OsdRateTicks(0), 1);
    CHECK_EQ(OsdRateTicks(3), 10);
    CHECK_EQ(OsdRateTicks(99), 10);
    CHECK_EQ(OsdRateTicks(-1), 1);
    CHECK_EQ(BlendRgb(0x000000u, 0xFFFFFFu, 50), 0x808080u);
    CHECK_EQ(BlendRgb(0x102030u, 0xFFFFFFu, 0), 0x102030u);
    CHECK_EQ(BlendRgb(0x102030u, 0x4AA6FFu, 100), 0x4AA6FFu);
    for (int i = 0; i < kOsdThemeCount; ++i) CHECK(OsdThemeName(static_cast<OsdTheme>(i))[0] != 0);
}

TEST(OsdMaskHasRoomPast32Items) {
    CHECK(static_cast<int>(OsdItem::GameRam) >= 32);
    CHECK(OsdBit(OsdItem::GameRam) > 0xFFFFFFFFull);
    CHECK(OsdShows(kOsdAllItems, OsdItem::Api));
    CHECK(OsdShows(kOsdAllItems, OsdItem::GameRam));
    CHECK(OsdShows(OsdGroupAllMask(OsdGroup::Frames), OsdItem::Api));
    CHECK(OsdShows(OsdGroupAllMask(OsdGroup::Cpu), OsdItem::GameRam));
}

TEST(DetailedPresetIncludesLatencyAndOldDetailedFollows) {
    CHECK(OsdShows(kOsdPresetDetailed, OsdItem::Latency));
    const OsdMask old = kOsdPresetDetailed & ~OsdBit(OsdItem::Latency);
    CHECK_EQ(MigrateOsdMask(old, 2), kOsdPresetDetailed);
    CHECK_EQ(MigrateOsdMask(old, kOsdMaskVersion), old);   // Chosen after 1.22: kept.
    const OsdMask custom = kOsdPresetStandard | OsdBit(OsdItem::Clock);
    CHECK_EQ(MigrateOsdMask(custom, 2), custom);
}

TEST(HardwareTitlesFollowTheChoice) {
    CHECK_EQ(OsdHwTitleText(OsdHwTitle::Type, L"GPU", L"RTX 4090", false, true), std::wstring(L"GPU"));
    CHECK_EQ(OsdHwTitleText(OsdHwTitle::TypeAndModel, L"GPU", L"RTX 4090", false, true), std::wstring(L"GPU \u00B7 RTX 4090"));
    CHECK_EQ(OsdHwTitleText(OsdHwTitle::Model, L"CPU", L"R7 9800X3D", false, true), std::wstring(L"R7 9800X3D"));
    CHECK_EQ(OsdHwTitleText(OsdHwTitle::Model, L"CPU", L"", false, true), std::wstring(L"CPU"));
    CHECK_EQ(OsdHwTitleText(OsdHwTitle::Automatic, L"GPU", L"RTX 4090", false, true), std::wstring(L"GPU"));
    CHECK_EQ(OsdHwTitleText(OsdHwTitle::Automatic, L"GPU", L"RTX 4090", true, true), std::wstring(L"GPU \u00B7 RTX 4090"));
}

TEST(VendorsAndOledTheme) {
    CHECK(HwVendorOf(L"NVIDIA GeForce RTX 4090") == HwVendor::Nvidia);
    CHECK(HwVendorOf(L"AMD Radeon RX 7900 XTX") == HwVendor::Amd);
    CHECK(HwVendorOf(L"AMD Ryzen 7 9800X3D 8-Core Processor") == HwVendor::Amd);
    CHECK(HwVendorOf(L"Intel(R) Core(TM) i9-14900K") == HwVendor::Intel);
    CHECK(HwVendorOf(L"Intel(R) Arc(TM) A770 Graphics") == HwVendor::Intel);
    CHECK(HwVendorOf(L"Unknown device") == HwVendor::Unknown);
    CHECK_EQ(HwVendorColor(HwVendor::Nvidia), 0x76B900u);
    CHECK(OsdThemeIsBlack(OsdTheme::OledBlack));
    CHECK(!OsdThemeIsBlack(static_cast<OsdTheme>(0)));
    CHECK(static_cast<int>(OsdTheme::OledBlack) < kOsdThemeCount);
}

TEST(MotionClarityItemJoinsSavedSetsButNotFpsOnly) {
    const OsdMask motion = OsdBit(OsdItem::Motion);
    CHECK(OsdShows(kOsdPresetStandard, OsdItem::Motion));
    CHECK(OsdShows(kOsdPresetDetailed, OsdItem::Motion));
    CHECK(!OsdShows(kOsdPresetFpsOnly, OsdItem::Motion));
    CHECK(OsdShows(OsdGroupAllMask(OsdGroup::Frames), OsdItem::Motion));
    // Sets saved by 1.61 and older (version 3) had no such item.
    CHECK_EQ(MigrateOsdMask(kOsdPresetStandard & ~motion, 3), kOsdPresetStandard);
    CHECK_EQ(MigrateOsdMask(kOsdPresetDetailed & ~motion, 3), kOsdPresetDetailed);
    CHECK_EQ(MigrateOsdMask(kOsdPresetFpsOnly, 3), kOsdPresetFpsOnly);
    CHECK_EQ(MigrateOsdMask(0, 3), OsdMask{0});
    const OsdMask custom = OsdBit(OsdItem::Fps) | OsdBit(OsdItem::Cap);
    CHECK_EQ(MigrateOsdMask(custom, 3), custom | motion);
    // A set saved by 1.63: the user's choice stays, also without the item.
    CHECK_EQ(MigrateOsdMask(kOsdPresetStandard & ~motion, kOsdMaskVersion), kOsdPresetStandard & ~motion);
    CHECK_EQ(MigrateOsdMask(custom, kOsdMaskVersion), custom);
    // The oldest sets land on today's presets too.
    CHECK_EQ(MigrateOsdMask((kOsdPresetStandard & ~motion) | OsdBit(OsdItem::Cap), 1), kOsdPresetStandard);
    CHECK_EQ(MigrateOsdMask(kOsdPresetDetailed & ~OsdBit(OsdItem::Latency) & ~motion, 2), kOsdPresetDetailed);
}

TEST(BuildWithoutTheMotionItemKeepsItInStepWithTheSet) {
    const OsdMask motion = OsdBit(OsdItem::Motion);
    // The Stable build's Overlay tab has no Motion clarity box.
    const auto items = OsdGroupItems(OsdGroup::Frames, false);
    CHECK(std::find(items.begin(), items.end(), OsdItem::Motion) == items.end());
    CHECK_EQ(items.size() + 1, OsdGroupItems(OsdGroup::Frames).size());
    CHECK(!OsdShows(OsdGroupAllMask(OsdGroup::Frames, false), OsdItem::Motion));
    CHECK_EQ(OsdGroupAllMask(OsdGroup::Frames, false) | motion, OsdGroupAllMask(OsdGroup::Frames));
    CHECK_EQ(OsdGroupAllMask(OsdGroup::Gpu, false), OsdGroupAllMask(OsdGroup::Gpu));
    // Ticking Standard's items one by one from FPS only lands on the Standard preset.
    CHECK_EQ(OsdTieMotion(kOsdPresetStandard & ~motion), kOsdPresetStandard);
    CHECK_EQ(OsdTieMotion(kOsdPresetFpsOnly | motion), kOsdPresetFpsOnly);
    CHECK_EQ(OsdTieMotion(motion), OsdMask{0});
    CHECK_EQ(OsdTieMotion(0), OsdMask{0});
}
