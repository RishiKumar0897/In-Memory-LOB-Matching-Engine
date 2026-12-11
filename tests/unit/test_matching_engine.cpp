#include "lob/core/matching_engine.h"
#include "recording_listener.h"

#include <gtest/gtest.h>

using namespace lob;

namespace {

NewOrder limit(OrderId id, Side side, Price price, Quantity qty,
               TimeInForce tif = TimeInForce::GTC) {
    return NewOrder{.client_order_id = id,
                    .price = price,
                    .qty = qty,
                    .symbolId = 1,
                    .traderId = 1,
                    .side = side,
                    .type = OrderType::Limit,
                    .tif = tif};
}

// Market orders carry price 0 and can't be GTC (the validator enforces both).
NewOrder market(OrderId id, Side side, Quantity qty, TimeInForce tif = TimeInForce::IOC) {
    return NewOrder{.client_order_id = id,
                    .price = 0,
                    .qty = qty,
                    .symbolId = 1,
                    .traderId = 1,
                    .side = side,
                    .type = OrderType::Market,
                    .tif = tif};
}

// Fresh engine per test. Each test usually sets up the book, calls rec.clear(),
// then sends the order under test, so only its events are checked.
class EngineTest : public ::testing::Test {
protected:
    void TearDown() override { engine.book().check_invariants(); }

    const ExecutionReport& er(std::size_t i) const { return rec.execution_reports.at(i); }

    test::RecordingListener rec;
    MatchingEngine<test::RecordingListener> engine{rec};
};

} // namespace

// ---------- new orders ----------

TEST_F(EngineTest, NonCrossingLimitRestsAndIsAcked) {
    engine.on(limit(1, Side::Buy, 100, 10));

    ASSERT_EQ(rec.events.size(), 1u);
    EXPECT_EQ(er(0).type, ExecType::New);
    EXPECT_EQ(er(0).orderId, 1u);
    EXPECT_EQ(er(0).leavesQty, 10u);
    EXPECT_EQ(er(0).cumQty, 0u);
    EXPECT_EQ(engine.book().best_bid(), 100);
}

// ---------- top of book / depth ----------

using Level = OrderBook::LevelInfo;

TEST_F(EngineTest, EmptyBookHasNoSpreadOrDepth) {
    EXPECT_FALSE(engine.book().spread().has_value());
    const auto d = engine.book().depth(5);
    EXPECT_TRUE(d.bids.empty());
    EXPECT_TRUE(d.asks.empty());
}

TEST_F(EngineTest, RestingOrdersBuildSpreadAndDepth) {
    engine.on(limit(1, Side::Buy, 100, 10));
    engine.on(limit(2, Side::Buy, 100, 5));  // joins the 100 level
    engine.on(limit(3, Side::Buy, 99, 7));
    engine.on(limit(4, Side::Sell, 103, 8));
    engine.on(limit(5, Side::Sell, 105, 4));
    ASSERT_TRUE(rec.trades.empty()); // nothing crossed

    const OrderBook& book = engine.book();
    EXPECT_EQ(book.best_bid(), 100);
    EXPECT_EQ(book.best_ask(), 103);
    EXPECT_EQ(book.spread(), 3);

    const auto d = book.depth(5);
    EXPECT_EQ(d.bids, (std::vector<Level>{{100, 15, 2}, {99, 7, 1}}));
    EXPECT_EQ(d.asks, (std::vector<Level>{{103, 8, 1}, {105, 4, 1}}));
}

TEST_F(EngineTest, TradesUpdateSpreadAndDepth) {
    engine.on(limit(1, Side::Buy, 100, 10));
    engine.on(limit(2, Side::Sell, 103, 8));
    engine.on(limit(3, Side::Sell, 105, 4));

    // Buy 10 @ 104: takes all 8 at 103, the 2 left over rest as the new best bid.
    engine.on(limit(4, Side::Buy, 104, 10));
    ASSERT_EQ(rec.trades.size(), 1u);

    const OrderBook& book = engine.book();
    EXPECT_EQ(book.best_bid(), 104);
    EXPECT_EQ(book.best_ask(), 105);
    EXPECT_EQ(book.spread(), 1);

    const auto d = book.depth(1); // only the top level per side
    EXPECT_EQ(d.bids, (std::vector<Level>{{104, 2, 1}}));
    EXPECT_EQ(d.asks, (std::vector<Level>{{105, 4, 1}}));
}

TEST_F(EngineTest, CrossingLimitTradesAtMakerPrice) {
    engine.on(limit(1, Side::Sell, 100, 10));
    rec.clear();
    engine.on(limit(2, Side::Buy, 101, 4));

    // New(taker), Trade, maker report, taker report
    ASSERT_EQ(rec.events.size(), 4u);
    EXPECT_TRUE(std::holds_alternative<ExecutionReport>(rec.events[0]));
    EXPECT_TRUE(std::holds_alternative<Trade>(rec.events[1]));

    ASSERT_EQ(rec.trades.size(), 1u);
    const Trade& t = rec.trades[0];
    EXPECT_EQ(t.makerId, 1u);
    EXPECT_EQ(t.takerId, 2u);
    EXPECT_EQ(t.price, 100);
    EXPECT_EQ(t.qty, 4u);
    EXPECT_EQ(t.aggressorSide, Side::Buy);

    ASSERT_EQ(rec.execution_reports.size(), 3u);
    EXPECT_EQ(er(0).type, ExecType::New);
    EXPECT_EQ(er(1).orderId, 1u); // maker
    EXPECT_EQ(er(1).type, ExecType::PartialFill);
    EXPECT_EQ(er(1).lastQty, 4u);
    EXPECT_EQ(er(1).leavesQty, 6u);
    EXPECT_EQ(er(1).price, 100);
    EXPECT_EQ(er(2).orderId, 2u); // taker
    EXPECT_EQ(er(2).type, ExecType::Fill);
    EXPECT_EQ(er(2).leavesQty, 0u);
    EXPECT_EQ(er(2).cumQty, 4u);

    EXPECT_EQ(engine.book().find_order(1)->remainingQuantity, 6u);
    EXPECT_EQ(engine.book().find_order(2), nullptr); // filled takers never rest
}

TEST_F(EngineTest, GtcLeftoverRests) {
    engine.on(limit(1, Side::Sell, 100, 10));
    engine.on(limit(2, Side::Buy, 100, 15));

    EXPECT_EQ(engine.book().order_count(), 1u);
    EXPECT_EQ(engine.book().best_bid(), 100);
    EXPECT_FALSE(engine.book().best_ask().has_value());
    EXPECT_EQ(engine.book().find_order(2)->remainingQuantity, 5u);
}

TEST_F(EngineTest, IocLeftoverIsCanceled) {
    engine.on(limit(1, Side::Sell, 100, 10));
    rec.clear();
    engine.on(limit(2, Side::Buy, 100, 15, TimeInForce::IOC));

    EXPECT_EQ(rec.execution_reports.back().type, ExecType::Canceled);
    EXPECT_EQ(rec.execution_reports.back().leavesQty, 5u);
    EXPECT_EQ(engine.book().order_count(), 0u);
}

TEST_F(EngineTest, MarketOrderWithNoLiquidityIsCanceled) {
    engine.on(market(1, Side::Buy, 10));
    EXPECT_EQ(rec.execution_reports.back().type, ExecType::Canceled);
    EXPECT_TRUE(rec.trades.empty());
    EXPECT_EQ(engine.book().order_count(), 0u);
}

TEST_F(EngineTest, MarketOrderSweepsLevels) {
    engine.on(limit(1, Side::Sell, 100, 5));
    engine.on(limit(2, Side::Sell, 102, 5));
    engine.on(market(3, Side::Buy, 10));

    ASSERT_EQ(rec.trades.size(), 2u);
    EXPECT_EQ(rec.trades[0].price, 100);
    EXPECT_EQ(rec.trades[1].price, 102);
    EXPECT_EQ(engine.book().order_count(), 0u);
}

TEST_F(EngineTest, FokThatCannotFillIsRejectedAndTouchesNothing) {
    engine.on(limit(1, Side::Sell, 100, 5));
    rec.clear();
    engine.on(limit(2, Side::Buy, 100, 10, TimeInForce::FOK));

    ASSERT_EQ(rec.events.size(), 1u);
    EXPECT_EQ(er(0).type, ExecType::Rejected);
    EXPECT_EQ(er(0).reason, RejectReason::FokCannotFill);
    EXPECT_EQ(engine.book().find_order(1)->remainingQuantity, 5u); // maker untouched
}

TEST_F(EngineTest, FokThatCanFillFillsCompletely) {
    engine.on(limit(1, Side::Sell, 100, 5));
    engine.on(limit(2, Side::Sell, 101, 5));
    rec.clear();
    engine.on(limit(3, Side::Buy, 101, 10, TimeInForce::FOK));

    EXPECT_EQ(rec.trades.size(), 2u);
    EXPECT_EQ(rec.execution_reports.back().type, ExecType::Fill);
    EXPECT_EQ(engine.book().order_count(), 0u);
}

// ---------- engine-assigned ids ----------

TEST_F(EngineTest, EngineAssignsSequentialIdsAndEchoesClientId) {
    engine.on(limit(500, Side::Buy, 100, 10));
    engine.on(limit(7, Side::Buy, 99, 10));

    ASSERT_EQ(rec.execution_reports.size(), 2u);
    EXPECT_EQ(er(0).orderId, 1u);
    EXPECT_EQ(er(0).clientOrderId, 500u);
    EXPECT_EQ(er(1).orderId, 2u);
    EXPECT_EQ(er(1).clientOrderId, 7u);
    EXPECT_NE(engine.book().find_order(1), nullptr);
    EXPECT_NE(engine.book().find_order(2), nullptr);
}

TEST_F(EngineTest, ReusedClientIdGetsItsOwnEngineId) {
    engine.on(limit(1, Side::Buy, 100, 10));
    engine.on(limit(1, Side::Buy, 99, 10)); // same client id, still accepted

    ASSERT_EQ(rec.execution_reports.size(), 2u);
    EXPECT_EQ(er(1).type, ExecType::New);
    EXPECT_EQ(er(1).orderId, 2u);
    EXPECT_EQ(engine.book().order_count(), 2u);
}

TEST_F(EngineTest, RejectedOrderConsumesNoEngineId) {
    engine.on(limit(10, Side::Buy, 100, 0)); // invalid qty
    engine.on(limit(11, Side::Buy, 100, 10));

    EXPECT_EQ(er(0).type, ExecType::Rejected);
    EXPECT_EQ(er(0).orderId, 0u);
    EXPECT_EQ(er(0).clientOrderId, 10u);
    EXPECT_EQ(er(1).orderId, 1u); // first accepted order still gets id 1
}

TEST_F(EngineTest, FillReportsCarryClientIdsForBothSides) {
    engine.on(limit(900, Side::Sell, 100, 10));
    rec.clear();
    engine.on(limit(901, Side::Buy, 100, 4));

    ASSERT_EQ(rec.execution_reports.size(), 3u); // New, maker fill, taker fill
    EXPECT_EQ(er(1).orderId, 1u);
    EXPECT_EQ(er(1).clientOrderId, 900u);
    EXPECT_EQ(er(2).orderId, 2u);
    EXPECT_EQ(er(2).clientOrderId, 901u);
}

TEST_F(EngineTest, CancelUsesEngineIdNotClientId) {
    engine.on(limit(42, Side::Buy, 100, 10)); // engine id 1
    rec.clear();

    engine.on(CancelOrder{42}); // client id is not an engine id
    EXPECT_EQ(er(0).reason, RejectReason::OrderNotFound);

    engine.on(CancelOrder{1});
    EXPECT_EQ(er(1).type, ExecType::Canceled);
    EXPECT_EQ(er(1).clientOrderId, 42u);
    EXPECT_EQ(engine.book().order_count(), 0u);
}

TEST_F(EngineTest, InvalidOrderIsRejectedByValidator) {
    engine.on(limit(1, Side::Buy, 100, 0));
    ASSERT_EQ(rec.events.size(), 1u);
    EXPECT_EQ(er(0).type, ExecType::Rejected);
    EXPECT_EQ(er(0).reason, RejectReason::InvalidQuantity);
    EXPECT_EQ(engine.book().order_count(), 0u);
}

TEST_F(EngineTest, SequenceNumbersStrictlyIncrease) {
    engine.on(limit(1, Side::Sell, 100, 5));
    engine.on(limit(2, Side::Sell, 100, 5));
    engine.on(limit(3, Side::Buy, 100, 10));

    std::uint64_t last = 0;
    for (const auto& ev : rec.events) {
        const std::uint64_t seq = std::visit([](const auto& e) { return e.seq; }, ev);
        EXPECT_GT(seq, last);
        last = seq;
    }
}

// ---------- cancel ----------

TEST_F(EngineTest, CancelRemovesOrder) {
    engine.on(limit(1, Side::Buy, 100, 10));
    rec.clear();
    engine.on(CancelOrder{1});

    ASSERT_EQ(rec.events.size(), 1u);
    EXPECT_EQ(er(0).type, ExecType::Canceled);
    EXPECT_EQ(er(0).leavesQty, 0u);
    EXPECT_EQ(engine.book().order_count(), 0u);
}

TEST_F(EngineTest, CancelUnknownIsRejected) {
    engine.on(CancelOrder{99});
    ASSERT_EQ(rec.events.size(), 1u);
    EXPECT_EQ(er(0).type, ExecType::Rejected);
    EXPECT_EQ(er(0).reason, RejectReason::OrderNotFound);
}

// ---------- modify ----------

TEST_F(EngineTest, ModifyReduceKeepsPriority) {
    engine.on(limit(1, Side::Buy, 100, 10));
    engine.on(limit(2, Side::Buy, 100, 10));
    rec.clear();

    engine.on(ModifyOrder{1, 100, 5});
    ASSERT_EQ(rec.events.size(), 1u);
    EXPECT_EQ(er(0).type, ExecType::Replaced);
    EXPECT_EQ(er(0).leavesQty, 5u);

    engine.on(limit(3, Side::Sell, 100, 5));
    ASSERT_EQ(rec.trades.size(), 1u);
    EXPECT_EQ(rec.trades[0].makerId, 1u); // 1 is still first in line
}

TEST_F(EngineTest, ModifyIncreaseLosesPriority) {
    engine.on(limit(1, Side::Buy, 100, 10));
    engine.on(limit(2, Side::Buy, 100, 10));
    engine.on(ModifyOrder{1, 100, 20});
    rec.clear();

    engine.on(limit(3, Side::Sell, 100, 5));
    ASSERT_EQ(rec.trades.size(), 1u);
    EXPECT_EQ(rec.trades[0].makerId, 2u); // 1 went to the back
}

TEST_F(EngineTest, ModifyPriceMovesTheOrder) {
    engine.on(limit(1, Side::Buy, 100, 10));
    engine.on(ModifyOrder{1, 98, 10});

    EXPECT_EQ(engine.book().best_bid(), 98);
    EXPECT_EQ(engine.book().level_count(Side::Buy), 1u); // old level removed
    EXPECT_EQ(engine.book().find_order(1)->price, 98);
}

TEST_F(EngineTest, ModifyAcrossTheSpreadTrades) {
    engine.on(limit(1, Side::Buy, 99, 10));
    engine.on(limit(2, Side::Sell, 100, 4));
    rec.clear();

    engine.on(ModifyOrder{1, 100, 10});
    EXPECT_EQ(er(0).type, ExecType::Replaced);
    ASSERT_EQ(rec.trades.size(), 1u);
    EXPECT_EQ(rec.trades[0].makerId, 2u);
    EXPECT_EQ(rec.trades[0].takerId, 1u);
    EXPECT_EQ(engine.book().find_order(1)->remainingQuantity, 6u); // leftover rests
    EXPECT_EQ(engine.book().best_bid(), 100);
}

TEST_F(EngineTest, ModifyPartiallyFilledOrderUsesTotalQuantity) {
    engine.on(limit(1, Side::Sell, 100, 100));
    engine.on(limit(2, Side::Buy, 100, 30)); // fills 30 of order 1
    rec.clear();

    engine.on(ModifyOrder{1, 100, 50}); // new total 50 → 20 left
    ASSERT_EQ(rec.events.size(), 1u);
    EXPECT_EQ(er(0).type, ExecType::Replaced);
    EXPECT_EQ(er(0).leavesQty, 20u);
    EXPECT_EQ(er(0).cumQty, 30u);
}

TEST_F(EngineTest, ModifyBelowFilledQuantityIsRejected) {
    engine.on(limit(1, Side::Sell, 100, 100));
    engine.on(limit(2, Side::Buy, 100, 30));
    rec.clear();

    engine.on(ModifyOrder{1, 100, 30});
    ASSERT_EQ(rec.events.size(), 1u);
    EXPECT_EQ(er(0).type, ExecType::Rejected);
    EXPECT_EQ(er(0).reason, RejectReason::InvalidModify);
    EXPECT_EQ(engine.book().find_order(1)->remainingQuantity, 70u); // unchanged
}

TEST_F(EngineTest, ModifyUnknownIsRejected) {
    engine.on(ModifyOrder{99, 100, 10});
    ASSERT_EQ(rec.events.size(), 1u);
    EXPECT_EQ(er(0).reason, RejectReason::OrderNotFound);
}

TEST_F(EngineTest, ModifyToInvalidPriceIsRejected) {
    engine.on(limit(1, Side::Buy, 100, 10));
    rec.clear();
    engine.on(ModifyOrder{1, -5, 10});

    ASSERT_EQ(rec.events.size(), 1u);
    EXPECT_EQ(er(0).reason, RejectReason::InvalidPrice);
    EXPECT_EQ(engine.book().find_order(1)->price, 100); // unchanged
}

// ---------- dispatch ----------

TEST_F(EngineTest, OnDispatchesEachCommandType) {
    engine.on(Command{limit(1, Side::Buy, 100, 10)});
    engine.on(Command{ModifyOrder{1, 101, 10}});
    EXPECT_EQ(engine.book().best_bid(), 101);
    engine.on(Command{CancelOrder{1}});
    EXPECT_EQ(engine.book().order_count(), 0u);
}

TEST_F(EngineTest, MarketPartialFillRemainderCancelled) {
    engine.on(limit(1, Side::Sell, 100, 5));
    rec.clear();
    engine.on(market(2, Side::Buy, 10));

    ASSERT_EQ(rec.trades.size(), 1u);
    EXPECT_EQ(rec.trades[0].qty, 5u);
    EXPECT_EQ(rec.execution_reports.back().type, ExecType::Canceled);
    EXPECT_EQ(rec.execution_reports.back().leavesQty, 5u);
    EXPECT_EQ(rec.execution_reports.back().cumQty, 5u);
    EXPECT_EQ(engine.book().order_count(), 0u); // remainder never rests
}

TEST_F(EngineTest, MarketSellSweepsBidsBestFirst) {
    engine.on(limit(1, Side::Buy, 98, 5));
    engine.on(limit(2, Side::Buy, 100, 5));
    rec.clear();
    engine.on(market(3, Side::Sell, 10));

    ASSERT_EQ(rec.trades.size(), 2u);
    EXPECT_EQ(rec.trades[0].price, 100); // best bid first
    EXPECT_EQ(rec.trades[1].price, 98);
    EXPECT_EQ(engine.book().order_count(), 0u);
}

TEST_F(EngineTest, MarketFokWithoutEnoughLiquidityIsRejected) {
    engine.on(limit(1, Side::Sell, 100, 5));
    rec.clear();
    engine.on(market(2, Side::Buy, 10, TimeInForce::FOK));

    ASSERT_EQ(rec.events.size(), 1u);
    EXPECT_EQ(er(0).type, ExecType::Rejected);
    EXPECT_EQ(er(0).reason, RejectReason::FokCannotFill);
    EXPECT_EQ(engine.book().find_order(1)->remainingQuantity, 5u); // book untouched
}

TEST_F(EngineTest, MarketFokWithEnoughLiquidityFills) {
    engine.on(limit(1, Side::Sell, 100, 5));
    engine.on(limit(2, Side::Sell, 105, 5));
    rec.clear();
    engine.on(market(3, Side::Buy, 10, TimeInForce::FOK));

    EXPECT_EQ(rec.trades.size(), 2u);
    EXPECT_EQ(rec.execution_reports.back().type, ExecType::Fill);
    EXPECT_EQ(engine.book().order_count(), 0u);
}
