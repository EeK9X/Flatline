#include "check.h"

#include "core/trace_loss.h"

using namespace spikebuster::core;

TEST(TraceLossCountsOnlyWhatIsNew) {
    TraceLossCounter counter;
    CHECK(!counter.Update(0, 0).Any());
    CHECK_EQ(counter.Update(12, 1).events, 12u);
    CHECK(!counter.Update(12, 1).Any());
    const auto more = counter.Update(15, 3);
    CHECK_EQ(more.events, 3u);
    CHECK_EQ(more.buffers, 2u);
    counter.Restart();   // A new trace counts from 0 again.
    CHECK_EQ(counter.Update(4, 0).events, 4u);
}

TEST(TraceLossSurvivesACounterWrap) {
    TraceLossCounter counter;
    counter.Update(0xFFFFFFFEu, 0);
    CHECK_EQ(counter.Update(3, 0).events, 5u);
}

TEST(TraceLossWarnsOnlyWhenSomethingWasDropped) {
    TraceLoss loss;
    CHECK(TraceLossWarning(loss).empty());
    CHECK_EQ(TraceLossReport(loss), std::wstring(L"Dropped by Windows: not read"));   // Not the same as 0.
    loss.Add(TraceLossCounter().Update(0, 0));
    CHECK(TraceLossWarning(loss).empty());
    CHECK_EQ(TraceLossReport(loss), std::wstring(L"Dropped by Windows: 0 events, 0 buffers"));
    loss.Add({1, 0, true});
    CHECK(TraceLossWarning(loss).find(L"dropped 1 frame event in this session") != std::wstring::npos);
    loss.Add({11, 2, true});
    CHECK(TraceLossWarning(loss).find(L"dropped 12 frame events in") != std::wstring::npos);
    CHECK_EQ(TraceLossReport(loss), std::wstring(L"Dropped by Windows: 12 events, 2 buffers"));
    CHECK(TraceLossWarning({0, 2, true}).find(L"dropped 2 blocks of frame events in") != std::wstring::npos);
}
