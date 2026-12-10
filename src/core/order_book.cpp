#include "lob/core/order_book.h"

#include <cassert>
#include <type_traits>

namespace lob {

bool OrderBook::add_order(const Order& order) {
    if (index_.contains(order.id)) {
        return false; // duplicate order ID
    }
    return with_side(order.side, [&](auto& levels) {
        // try_emplace returns {iterator, inserted}; it creates an empty Level if the price is new
        auto lvl = levels.try_emplace(order.price).first;
        lvl->second.push_back(order);

        Locator loc{order.side, order.price, std::prev(lvl->second.end()), {}, {}};

        // levels is BidLevels or AskLevels, so put the iterator in the matching field
        if constexpr (std::is_same_v<std::decay_t<decltype(levels)>, BidLevels>)
            loc.bidLevel = lvl;
        else
            loc.askLevel = lvl;

        index_.emplace(order.id, loc);
        return true;
    });
}

bool OrderBook::cancel_order(OrderId orderId) {
    auto index = index_.find(orderId);
    if (index == index_.end()) {
        return false; // order not found
    }
    const Locator loc = index->second;

    with_side(loc.side, [&](auto& levels) {
        auto lvl = [&] {
            if constexpr (std::is_same_v<std::decay_t<decltype(levels)>, BidLevels>)
                return loc.bidLevel;
            else
                return loc.askLevel;
        }();
        lvl->second.erase(loc.it);
        if (lvl->second.empty())
            levels.erase(lvl);
    });
    index_.erase(index);
    return true;
}

std::optional<Price> OrderBook::best_bid() const {
    if (bids_.empty())
        return std::nullopt;
    return bids_.begin()->first;
}

std::optional<Price> OrderBook::best_ask() const {
    if (asks_.empty())
        return std::nullopt;
    return asks_.begin()->first;
}

const Order* OrderBook::find_order(OrderId orderId) const {
    auto it = index_.find(orderId);
    return it == index_.end() ? nullptr : &*it->second.it;
}

std::size_t OrderBook::level_count(Side side) const {
    return side == Side::Buy ? bids_.size() : asks_.size();
}

bool OrderBook::reduce_quantity(OrderId orderId, Quantity newQty) {
    auto it = index_.find(orderId);
    if (it == index_.end()) {
        return false; // order not found
    }
    Order& order = *it->second.it;
    // newQty is the new TOTAL quantity (including what's already filled)
    if (newQty <= order.cumulativeFilledQuantity)
        return false; // nothing left to trade
    if (newQty >= order.originalQuantity)
        return false; // not a reduction
    order.originalQuantity = newQty;
    order.remainingQuantity = newQty - order.cumulativeFilledQuantity;
    return true;
}

bool OrderBook::can_fill(Side takerSide, Price limit, bool market, Quantity qty) const {
    Quantity available = 0;
    auto sum = [&](const auto& levels, auto crosses) {
        for (const auto& [price, level] : levels) {
            if (!crosses(price))
                break;
            for (const Order& maker : level) {
                available += maker.remainingQuantity;
                if (available >= qty)
                    return true;
            }
        }
        return false;
    };
    if (takerSide == Side::Buy) {
        return sum(asks_, [&](Price ask) { return market || limit >= ask; });
    } else {
        return sum(bids_, [&](Price bid) { return market || limit <= bid; });
    }
}

void OrderBook::check_invariants() const {
    std::size_t count = 0;
    auto check = [&](const auto& levels, Side side) {
        for (const auto& [price, level] : levels) {
            assert(!level.empty());
            for (const Order& order : level) {
                ++count;
                assert(order.price == price && order.side == side);
                auto it = index_.find(order.id);
                assert(it != index_.end());
                assert(&*it->second.it == &order);
                assert(it->second.side == side && it->second.price == price);
                assert(order.remainingQuantity + order.cumulativeFilledQuantity ==
                       order.originalQuantity);
                assert(order.remainingQuantity >
                       0); // filled orders should be removed from the book
            }
        }
    };
    check(bids_, Side::Buy);
    check(asks_, Side::Sell);
    assert(count == index_.size());
}

std::optional<Price> OrderBook::spread() const {
    if (bids_.empty() || asks_.empty())
        return std::nullopt;
    return asks_.begin()->first - bids_.begin()->first;
}

OrderBook::Depth OrderBook::depth(size_t n) const {
    Depth d;
    auto collect = [n](const auto& levels, std::vector<LevelInfo>& out) {
        out.reserve(std::min(n, levels.size()));
        for (const auto& [price, level] : levels) {
            if (out.size() == n)
                break;
            std::uint64_t total = 0;
            for (const Order& order : level)
                total += order.remainingQuantity;
            out.push_back({price, total, level.size()});
        }
    };
    collect(bids_, d.bids);
    collect(asks_, d.asks);
    return d;
}

} // namespace lob
