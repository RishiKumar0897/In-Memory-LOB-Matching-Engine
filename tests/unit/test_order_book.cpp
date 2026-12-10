#include "lob/core/order_book.h"

#include <gtest/gtest.h>

#include <vector>

using namespace lob;

namespace {

// A resting GTC limit order with nothing filled yet.
Order limit(OrderId id, Side side, Price price, Quantity qty) {
    return Order{.id = id,
                 .price = price,
                 .timestamp = 0,
                 .originalQuantity = qty,
                 .remainingQuantity = qty,
                 .cumulativeFilledQuantity = 0,
                 .traderId = 1,
                 .symbolId = 1,
                 .side = side,
                 .orderType = OrderType::Limit,
                 .timeInForce = TimeInForce::GTC};
}

// One fill as seen by the match callback.
struct Fill {
    OrderId maker;
    Quantity qty;
    Price price;
};

// Run `taker` against the book and return every fill, in order.
std::vector<Fill> match(OrderBook& book, Order& taker) {
    std::vector<Fill> fills;
    book.match_order(taker, [&](const Order& maker, Quantity qty, Price price) {
        fills.push_back({maker.id, qty, price});
    });
    return fills;
}

// Every test gets a fresh book, and the invariants are checked after each one.
class OrderBookTest : public ::testing::Test {
protected:
    void TearDown() override { book.check_invariants(); }
    OrderBook book;
};

} // namespace

// ---------- adding ----------

TEST_F(OrderBookTest, StartsEmpty) {
    EXPECT_EQ(book.order_count(), 0u); // 0u = unsigned, avoids a signed/unsigned warning
    EXPECT_FALSE(book.best_bid().has_value());
    EXPECT_FALSE(book.best_ask().has_value());
}

TEST_F(OrderBookTest, AddSetsBestBidAndAsk) {
    EXPECT_TRUE(book.add_order(limit(1, Side::Buy, 100, 10)));
    EXPECT_TRUE(book.add_order(limit(2, Side::Sell, 105, 10)));

    EXPECT_EQ(book.best_bid(), 100);
    EXPECT_EQ(book.best_ask(), 105);
    EXPECT_EQ(book.order_count(), 2u);
    EXPECT_EQ(book.level_count(Side::Buy), 1u);
    EXPECT_EQ(book.level_count(Side::Sell), 1u);
}

// Tests the comparators: bids highest first, asks lowest first.
TEST_F(OrderBookTest, BestPricesAreHighestBidAndLowestAsk) {
    book.add_order(limit(1, Side::Buy, 100, 10));
    book.add_order(limit(2, Side::Buy, 101, 10));
    book.add_order(limit(3, Side::Buy, 99, 10));
    book.add_order(limit(4, Side::Sell, 110, 10));
    book.add_order(limit(5, Side::Sell, 109, 10));
    book.add_order(limit(6, Side::Sell, 111, 10));

    EXPECT_EQ(book.best_bid(), 101);
    EXPECT_EQ(book.best_ask(), 109);
    EXPECT_EQ(book.level_count(Side::Buy), 3u);
}

TEST_F(OrderBookTest, SamePriceSharesOneLevel) {
    book.add_order(limit(1, Side::Buy, 100, 10));
    book.add_order(limit(2, Side::Buy, 100, 10));
    EXPECT_EQ(book.order_count(), 2u);
    EXPECT_EQ(book.level_count(Side::Buy), 1u);
}

TEST_F(OrderBookTest, DuplicateIdIsRefused) {
    EXPECT_TRUE(book.add_order(limit(1, Side::Buy, 100, 10)));
    EXPECT_FALSE(book.add_order(limit(1, Side::Sell, 105, 5)));
    EXPECT_EQ(book.order_count(), 1u);
    EXPECT_FALSE(book.best_ask().has_value()); // the duplicate didn't sneak in
}

TEST_F(OrderBookTest, FindReturnsTheStoredOrder) {
    book.add_order(limit(7, Side::Sell, 105, 25));
    const Order* o = book.find_order(7);
    ASSERT_NE(o, nullptr);
    EXPECT_EQ(o->price, 105);
    EXPECT_EQ(o->remainingQuantity, 25u);
    EXPECT_EQ(book.find_order(8), nullptr);
}

// ---------- cancelling ----------

TEST_F(OrderBookTest, CancelLastOrderRemovesTheLevel) {
    book.add_order(limit(1, Side::Buy, 100, 10));
    book.add_order(limit(2, Side::Buy, 99, 10));

    EXPECT_TRUE(book.cancel_order(1));
    EXPECT_EQ(book.order_count(), 1u);
    EXPECT_EQ(book.level_count(Side::Buy), 1u); // the 100 level is gone
    EXPECT_EQ(book.best_bid(), 99);
    EXPECT_EQ(book.find_order(1), nullptr);
}

TEST_F(OrderBookTest, CancelUnknownIdReturnsFalse) {
    EXPECT_FALSE(book.cancel_order(42));
    book.add_order(limit(1, Side::Buy, 100, 10));
    book.cancel_order(1);
    EXPECT_FALSE(book.cancel_order(1)); // already gone
}

TEST_F(OrderBookTest, CancelMiddleOrderKeepsTheOthersInOrder) {
    book.add_order(limit(1, Side::Sell, 100, 10));
    book.add_order(limit(2, Side::Sell, 100, 10));
    book.add_order(limit(3, Side::Sell, 100, 10));
    book.cancel_order(2);

    Order taker = limit(9, Side::Buy, 100, 20);
    auto fills = match(book, taker);
    ASSERT_EQ(fills.size(), 2u);
    EXPECT_EQ(fills[0].maker, 1u);
    EXPECT_EQ(fills[1].maker, 3u);
}

// ---------- matching ----------

TEST_F(OrderBookTest, BuyStopsWhenAskIsAboveItsLimit) {
    book.add_order(limit(1, Side::Sell, 101, 10));
    Order taker = limit(9, Side::Buy, 100, 10);
    EXPECT_TRUE(match(book, taker).empty());
    EXPECT_EQ(taker.remainingQuantity, 10u);
    EXPECT_EQ(book.order_count(), 1u);
}

TEST_F(OrderBookTest, SellStopsWhenBidIsBelowItsLimit) {
    book.add_order(limit(1, Side::Buy, 99, 10));
    Order taker = limit(9, Side::Sell, 100, 10);
    EXPECT_TRUE(match(book, taker).empty());
}

TEST_F(OrderBookTest, TradesAtTheMakersPrice) {
    book.add_order(limit(1, Side::Sell, 100, 10));
    Order taker = limit(9, Side::Buy, 105, 10);
    auto fills = match(book, taker);
    ASSERT_EQ(fills.size(), 1u);
    EXPECT_EQ(fills[0].price, 100);
}

// Best price first; within a price, earliest first.
TEST_F(OrderBookTest, PricePriorityThenTimePriority) {
    book.add_order(limit(1, Side::Sell, 101, 10));
    book.add_order(limit(2, Side::Sell, 100, 10));
    book.add_order(limit(3, Side::Sell, 100, 10));

    Order taker = limit(9, Side::Buy, 101, 30);
    auto fills = match(book, taker);
    ASSERT_EQ(fills.size(), 3u);
    EXPECT_EQ(fills[0].maker, 2u);
    EXPECT_EQ(fills[1].maker, 3u);
    EXPECT_EQ(fills[2].maker, 1u);
    EXPECT_TRUE(taker.isFilled());
    EXPECT_EQ(book.order_count(), 0u);
    EXPECT_EQ(book.level_count(Side::Sell), 0u);
}

TEST_F(OrderBookTest, PartialFillLeavesMakerAtTheFront) {
    book.add_order(limit(1, Side::Sell, 100, 10));
    book.add_order(limit(2, Side::Sell, 100, 10));

    Order t1 = limit(8, Side::Buy, 100, 4);
    match(book, t1);
    ASSERT_NE(book.find_order(1), nullptr);
    EXPECT_EQ(book.find_order(1)->remainingQuantity, 6u);
    EXPECT_EQ(book.find_order(1)->cumulativeFilledQuantity, 4u);

    Order t2 = limit(9, Side::Buy, 100, 8);
    auto fills = match(book, t2);
    ASSERT_EQ(fills.size(), 2u);
    EXPECT_EQ(fills[0].maker, 1u); // still first in line
    EXPECT_EQ(fills[0].qty, 6u);
    EXPECT_EQ(fills[1].maker, 2u);
    EXPECT_EQ(fills[1].qty, 2u);
}

TEST_F(OrderBookTest, MarketOrderIgnoresPrice) {
    book.add_order(limit(1, Side::Sell, 500, 10));
    Order taker = limit(9, Side::Buy, 0, 10);
    taker.orderType = OrderType::Market;
    EXPECT_EQ(match(book, taker).size(), 1u);
    EXPECT_TRUE(taker.isFilled());
}

TEST_F(OrderBookTest, TakerLargerThanBookIsLeftWithTheRest) {
    book.add_order(limit(1, Side::Buy, 100, 10));
    Order taker = limit(9, Side::Sell, 100, 25);
    match(book, taker);
    EXPECT_EQ(taker.remainingQuantity, 15u);
    EXPECT_EQ(book.order_count(), 0u);
}

// ---------- reduce / can_fill ----------

TEST_F(OrderBookTest, ReduceQuantityKeepsPriority) {
    book.add_order(limit(1, Side::Sell, 100, 10));
    book.add_order(limit(2, Side::Sell, 100, 10));

    EXPECT_TRUE(book.reduce_quantity(1, 3));
    EXPECT_EQ(book.find_order(1)->remainingQuantity, 3u);
    EXPECT_EQ(book.find_order(1)->originalQuantity, 3u);

    Order taker = limit(9, Side::Buy, 100, 3);
    auto fills = match(book, taker);
    ASSERT_EQ(fills.size(), 1u);
    EXPECT_EQ(fills[0].maker, 1u);
}

TEST_F(OrderBookTest, ReduceQuantityRefusesNonReductions) {
    book.add_order(limit(1, Side::Sell, 100, 10));
    EXPECT_FALSE(book.reduce_quantity(1, 10)); // same
    EXPECT_FALSE(book.reduce_quantity(1, 11)); // bigger
    EXPECT_FALSE(book.reduce_quantity(1, 0));  // nothing left
    EXPECT_FALSE(book.reduce_quantity(2, 5));  // unknown id
    EXPECT_EQ(book.find_order(1)->remainingQuantity, 10u);
}

TEST_F(OrderBookTest, ReduceQuantityAfterPartialFill) {
    book.add_order(limit(1, Side::Sell, 100, 100));
    Order taker = limit(9, Side::Buy, 100, 30);
    match(book, taker);

    EXPECT_FALSE(book.reduce_quantity(1, 30)); // would leave 0
    EXPECT_TRUE(book.reduce_quantity(1, 50));  // new total 50, 30 filled, 20 left
    EXPECT_EQ(book.find_order(1)->remainingQuantity, 20u);
}

TEST_F(OrderBookTest, CanFillCountsOnlyCrossingLevels) {
    book.add_order(limit(1, Side::Sell, 100, 10));
    book.add_order(limit(2, Side::Sell, 101, 10));
    book.add_order(limit(3, Side::Sell, 102, 10));

    EXPECT_TRUE(book.can_fill(Side::Buy, 101, false, 20));
    EXPECT_FALSE(book.can_fill(Side::Buy, 101, false, 21));
    EXPECT_TRUE(book.can_fill(Side::Buy, 0, true, 30)); // market: every level counts
    EXPECT_FALSE(book.can_fill(Side::Buy, 0, true, 31));
    EXPECT_FALSE(book.can_fill(Side::Sell, 100, false, 1)); // no bids at all
    EXPECT_EQ(book.order_count(), 3u);                      // read-only
}

TEST_F(OrderBookTest, SpreadWhenOneSideEmpty) {
    EXPECT_FALSE(book.spread().has_value());
    book.add_order(limit(1, Side::Buy, 100, 10));
    EXPECT_FALSE(book.spread().has_value());
    book.add_order(limit(2, Side::Sell, 105, 10));
    EXPECT_EQ(book.spread(), 5);
}

TEST_F(OrderBookTest, SpreadValue) {
    book.add_order(limit(1, Side::Buy, 100, 10));
    book.add_order(limit(2, Side::Sell, 105, 10));
    EXPECT_EQ(book.spread(), 5);
    book.add_order(limit(3, Side::Buy, 101, 10));
    EXPECT_EQ(book.spread(), 4);
    book.add_order(limit(4, Side::Sell, 106, 10));
    EXPECT_EQ(book.spread(), 4);
}

TEST_F(OrderBookTest, OrdersAddedToExistingLevel) {
    book.add_order(limit(1, Side::Buy, 100, 10));
    book.add_order(limit(2, Side::Buy, 100, 20));
    EXPECT_EQ(book.level_count(Side::Buy), 1u);
    EXPECT_EQ(book.find_order(1)->remainingQuantity, 10u);
    EXPECT_EQ(book.find_order(2)->remainingQuantity, 20u);
}

TEST_F(OrderBookTest, DepthCombinesALevel) {
    book.add_order(limit(1, Side::Buy, 100, 10));
    book.add_order(limit(2, Side::Buy, 100, 20));
    auto d = book.depth(100);
    ASSERT_EQ(d.bids.size(), 1u);
    EXPECT_EQ(d.bids[0].price, 100);
    EXPECT_EQ(d.bids[0].totalQty, 30u);
}

TEST_F(OrderBookTest, DepthOrderAndLimit) {
    book.add_order(limit(1, Side::Buy, 100, 10));
    book.add_order(limit(2, Side::Buy, 101, 20));
    book.add_order(limit(3, Side::Sell, 105, 30));
    book.add_order(limit(4, Side::Sell, 104, 40));

    auto d = book.depth(100);
    ASSERT_EQ(d.bids.size(), 2u);
    EXPECT_EQ(d.bids[0].price, 101);
    EXPECT_EQ(d.bids[0].totalQty, 20u);
    EXPECT_EQ(d.bids[1].price, 100);
    EXPECT_EQ(d.bids[1].totalQty, 10u);

    ASSERT_EQ(d.asks.size(), 2u);
    EXPECT_EQ(d.asks[0].price, 104);
    EXPECT_EQ(d.asks[0].totalQty, 40u);
    EXPECT_EQ(d.asks[1].price, 105);
    EXPECT_EQ(d.asks[1].totalQty, 30u);
}

TEST_F(OrderBookTest, NLargerThanNumberOfLevels) {
    book.add_order(limit(1, Side::Buy, 100, 10));
    book.add_order(limit(2, Side::Buy, 101, 20));
    book.add_order(limit(3, Side::Sell, 105, 30));
    book.add_order(limit(4, Side::Sell, 104, 40));

    auto d = book.depth(100);
    ASSERT_EQ(d.bids.size(), 2u);
    ASSERT_EQ(d.asks.size(), 2u);

    auto d2 = book.depth(5);
    EXPECT_EQ(d2.bids.size(), 2u);
    EXPECT_EQ(d2.asks.size(), 2u);
}

TEST_F(OrderBookTest, DepthAfterPartialFill) {
    book.add_order(limit(1, Side::Buy, 100, 10));
    book.add_order(limit(2, Side::Buy, 101, 20));
    book.add_order(limit(3, Side::Sell, 105, 30));
    book.add_order(limit(4, Side::Sell, 104, 40));

    Order taker = limit(9, Side::Buy, 105, 25);
    match(book, taker);

    auto d = book.depth(100);
    ASSERT_EQ(d.bids.size(), 2u);
    EXPECT_EQ(d.bids[0].price, 101);
    EXPECT_EQ(d.bids[0].totalQty, 20u);
    EXPECT_EQ(d.bids[1].price, 100);
    EXPECT_EQ(d.bids[1].totalQty, 10u);

    ASSERT_EQ(d.asks.size(), 2u);
    EXPECT_EQ(d.asks[0].price, 104);
    EXPECT_EQ(d.asks[0].totalQty, 15u);
    EXPECT_EQ(d.asks[1].price, 105);
    EXPECT_EQ(d.asks[1].totalQty, 30u); // partial fill
}

TEST_F(OrderBookTest, DepthAfterCancel) {
    book.add_order(limit(1, Side::Buy, 100, 10));
    book.add_order(limit(2, Side::Buy, 101, 20));
    book.add_order(limit(3, Side::Sell, 105, 30));
    book.add_order(limit(4, Side::Sell, 104, 40));

    book.cancel_order(2);
    book.cancel_order(4);

    auto d = book.depth(100);
    ASSERT_EQ(d.bids.size(), 1u);
    EXPECT_EQ(d.bids[0].price, 100);
    EXPECT_EQ(d.bids[0].totalQty, 10u);

    ASSERT_EQ(d.asks.size(), 1u);
    EXPECT_EQ(d.asks[0].price, 105);
    EXPECT_EQ(d.asks[0].totalQty, 30u);
}

// A buy sweeps two ask levels: filled makers leave the book, the emptied level is pruned,
// and the partly filled maker keeps a valid index entry (it can still be found and canceled).
TEST_F(OrderBookTest, SweepLeavesBookConsistent) {
    book.add_order(limit(1, Side::Sell, 100, 5));
    book.add_order(limit(2, Side::Sell, 100, 5));
    book.add_order(limit(3, Side::Sell, 101, 5));

    Order taker = limit(9, Side::Buy, 101, 12);
    auto fills = match(book, taker);

    ASSERT_EQ(fills.size(), 3u);
    EXPECT_EQ(fills[0].maker, 1u);
    EXPECT_EQ(fills[0].qty, 5u);
    EXPECT_EQ(fills[0].price, 100);
    EXPECT_EQ(fills[1].maker, 2u);
    EXPECT_EQ(fills[1].qty, 5u);
    EXPECT_EQ(fills[1].price, 100);
    EXPECT_EQ(fills[2].maker, 3u);
    EXPECT_EQ(fills[2].qty, 2u);
    EXPECT_EQ(fills[2].price, 101);
    EXPECT_TRUE(taker.isFilled());

    // filled makers are gone from the index
    EXPECT_EQ(book.find_order(1), nullptr);
    EXPECT_EQ(book.find_order(2), nullptr);

    // level 100 pruned, 101 is now best with the leftover
    EXPECT_EQ(book.level_count(Side::Sell), 1u);
    EXPECT_EQ(book.best_ask(), 101);
    ASSERT_NE(book.find_order(3), nullptr);
    EXPECT_EQ(book.find_order(3)->remainingQuantity, 3u);
    book.check_invariants();

    // the survivor's Locator still points at a live level
    EXPECT_TRUE(book.cancel_order(3));
    EXPECT_EQ(book.order_count(), 0u);
    EXPECT_EQ(book.level_count(Side::Sell), 0u);
}

// Same on the bid side: a sell sweeps from the highest bid down.
TEST_F(OrderBookTest, SellSweepLeavesBookConsistent) {
    book.add_order(limit(1, Side::Buy, 101, 5));
    book.add_order(limit(2, Side::Buy, 100, 5));
    book.add_order(limit(3, Side::Buy, 100, 5));

    Order taker = limit(9, Side::Sell, 100, 7);
    auto fills = match(book, taker);

    ASSERT_EQ(fills.size(), 2u);
    EXPECT_EQ(fills[0].maker, 1u);
    EXPECT_EQ(fills[0].price, 101);
    EXPECT_EQ(fills[1].maker, 2u);
    EXPECT_EQ(fills[1].qty, 2u);
    EXPECT_EQ(fills[1].price, 100);

    EXPECT_EQ(book.find_order(1), nullptr);
    EXPECT_EQ(book.level_count(Side::Buy), 1u);
    EXPECT_EQ(book.best_bid(), 100);
    EXPECT_EQ(book.find_order(2)->remainingQuantity, 3u);
    book.check_invariants();

    EXPECT_TRUE(book.cancel_order(2));
    EXPECT_TRUE(book.cancel_order(3));
    EXPECT_EQ(book.order_count(), 0u);
}
