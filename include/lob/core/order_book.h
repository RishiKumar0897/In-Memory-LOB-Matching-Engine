#pragma once
#include "lob/common/types.h"
#include "lob/protocol/messages.h"

#include <cstddef>
#include <functional>
#include <vector>
#include <list>
#include <map>
#include <optional>
#include <unordered_map>
#include <concepts>
#include <algorithm>

namespace lob {

//any callable that can be called as f (maker, qty, price)
template <class F>
concept FillCallback = std::invocable<F&, const Order&, Quantity, Price>;

class OrderBook {
public:
    using Level = std::list<Order>; // orders at one price, in arrival order

    using BidLevels = std::map<Price, Level, std::greater<Price>>; // best bid first
    using AskLevels = std::map<Price, Level>; // best ask first

    struct Locator {
        Side side;
        Price price;
        Level::iterator it; // points to the order in the level
        BidLevels::iterator bidLevel; //valid if side is Buy
        AskLevels::iterator askLevel; //valid if side is Sell
    };

    bool add_order(const Order& order);
    bool cancel_order(OrderId orderId);
    const Order* find_order(OrderId orderId) const;

    std::optional<Price> best_bid() const;
    std::optional<Price> best_ask() const;

    std::optional<Price> spread() const; //best ask - best bid
    

    std::size_t order_count() const { return index_.size(); } // number of resting orders
    std::size_t level_count(Side side) const; // number of price levels on that side

    template <FillCallback OnFill>
    void match_order(Order& taker, OnFill&& on_fill) {
        auto run = [&](auto& levels, auto crosses) {
            while (!taker.isFilled() && !levels.empty()) {
                auto level = levels.begin();
                if (!crosses(level->first)) break; // no more matches

                Level& q = level->second;
                while (!taker.isFilled() && !q.empty()) {
                    Order& maker = q.front();
                    Quantity qty = std::min(taker.remainingQuantity, maker.remainingQuantity);
                    maker.fill(qty);
                    taker.fill(qty);
                    on_fill(maker, qty, level->first); //trade happens at maker's price

                    if (maker.isFilled()) {
                        index_.erase(maker.id); //erase from index before erasing from level, because Locator::it will be invalidated
                        q.pop_front(); // after this, maker is no longer in the book

                    }
                }
                if (q.empty()) {
                    levels.erase(level);
                }
            }
        };

        const bool market = taker.orderType == OrderType::Market;
        if (taker.side == Side::Buy) {
            run(asks_, [&](Price ask) { return market || taker.price >= ask; });
        } else {
            run(bids_, [&](Price bid) { return market || taker.price <= bid; });
        }
    }

    bool reduce_quantity (OrderId orderId, Quantity newQty);
    bool can_fill(Side takerSide, Price limit, bool market, Quantity qty) const;
    void check_invariants() const; // for unit tests only; checks that the index and levels are consistent


    struct LevelInfo {
        Price price;
        std::uint64_t totalQty;
        std::size_t orderCount;
        bool operator==(const LevelInfo&) const = default;
    };

    struct Depth {
        std::vector<LevelInfo> bids;
        std::vector<LevelInfo> asks;
    };

    Depth depth(std::size_t n) const;

private:
    BidLevels bids_;
    AskLevels asks_;
    std::unordered_map<OrderId, Locator> index_; // find an order's level and position in O(1)

    //calls f(levels) with the right map for this side (f being a generic lambda)
    template <typename F>
    decltype(auto) with_side(Side s, F&& f) {
        return s == Side::Buy ? f(bids_) : f(asks_);
    }
};


} // namespace lob
