// Text size slider stops (1.76, core/text_size.h).
#include "check.h"

#include "core/text_size.h"

using namespace spikebuster::core;

TEST(TextSizeHasFiveStopsWithTheDefaultInTheMiddle) {
    CHECK_EQ(static_cast<int>(kTextSizeStops.size()), 5);
    CHECK_EQ(kTextSizeStops[0], 70);
    CHECK_EQ(kTextSizeStops[1], 85);
    CHECK_EQ(kTextSizeStops[2], 100);
    CHECK_EQ(kTextSizeStops[3], 125);
    CHECK_EQ(kTextSizeStops[4], 150);
    CHECK_EQ(kDefaultTextSizeStop, static_cast<int>(kTextSizeStops.size()) / 2);
    CHECK_EQ(kTextSizeStops[static_cast<size_t>(kDefaultTextSizeStop)], 100);
    // Two stops below the default and two above.
    CHECK_EQ(kDefaultTextSizeStop, static_cast<int>(kTextSizeStops.size()) - 1 - kDefaultTextSizeStop);
}

TEST(EveryStopLoadsAsItself) {
    for (size_t i = 0; i < kTextSizeStops.size(); ++i) CHECK_EQ(TextSizeStopFor(kTextSizeStops[i]), static_cast<int>(i));
}

TEST(OldLargeSizesLoadAs150) {
    CHECK_EQ(TextSizeAtStop(TextSizeStopFor(175)), 150);
    CHECK_EQ(TextSizeAtStop(TextSizeStopFor(200)), 150);
}

TEST(UnknownSizesLoadAs100) {
    CHECK_EQ(TextSizeAtStop(TextSizeStopFor(0)), 100);
    CHECK_EQ(TextSizeAtStop(TextSizeStopFor(-5)), 100);
    CHECK_EQ(TextSizeAtStop(TextSizeStopFor(110)), 100);
    CHECK_EQ(TextSizeAtStop(TextSizeStopFor(999)), 100);
}

TEST(SliderPositionsAreClamped) {
    CHECK_EQ(TextSizeAtStop(-3), 70);
    CHECK_EQ(TextSizeAtStop(5), 150);
    CHECK_EQ(TextSizeAtStop(99), 150);
}

// The expanded view opens where it fits, if need be a little smaller, and else the compact one does.
TEST(TheExpandedViewNeedsFourFifthsOfItsWidth) {
    CHECK(ViewFits(1920, 720, 80));
    CHECK(ViewFits(720, 720, 80));
    CHECK(ViewFits(576, 720, 80));
    CHECK(!ViewFits(575, 720, 80));
    CHECK(ViewFits(3840, 2160, 80));    // A 4K TV at 300%.
    CHECK(!ViewFits(1366, 2160, 80));
}
