#include <gtest/gtest.h>
#include "recording_listener.h"
#include "lob/core/matching_engine.h"

using namespace lob;

TEST(RecordingListener, RecordsEventsInOrder) {
    test::RecordingListener rec;
    rec.onTrade(Trade{});
    rec.onExecutionReport(ExecutionReport{});

    ASSERT_EQ(rec.events.size(), 2u);
    EXPECT_TRUE(std::holds_alternative<Trade>(rec.events[0]));
    EXPECT_TRUE(std::holds_alternative<ExecutionReport>(rec.events[1]));
    EXPECT_EQ(rec.trades.size(), 1u);
    EXPECT_EQ(rec.execution_reports.size(), 1u);
}

TEST(MatchingEngine, ConstructsWithRecordingListener) {
    test::RecordingListener rec;
    MatchingEngine<test::RecordingListener> engine(rec);
    EXPECT_EQ(engine.book().order_count(), 0u);
    EXPECT_TRUE(rec.events.empty());
}