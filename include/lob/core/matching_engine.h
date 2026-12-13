#pragma once

#include "lob/core/listener.h"
#include "lob/core/order_book.h"
#include "lob/core/validator.h"
#include "lob/protocol/messages.h"

#include <variant>
#include <type_traits>

namespace lob {
template <EngineListener Listener>
class MatchingEngine {
public:
    explicit MatchingEngine(Listener& listener) : listener_(listener) {}

    // every heandler returns void
    //  results go out through listener_

    const OrderBook& book() const { return book_; }

    // one entry point for every command
    void on(const Command& cmd) {
        std::visit(
            [&](const auto& m) {
                using T = std::decay_t<decltype(m)>;
                if constexpr (std::is_same_v<T, NewOrder>)
                    onNewOrder(m);
                else if constexpr (std::is_same_v<T, CancelOrder>)
                    onCancelOrder(m);
                else
                    onModifyOrder(m);
            },
            cmd);
    }

private:
    void emit(const ExecutionReport& er) { listener_.onExecutionReport(er); }
    void emit(const Trade& t) { listener_.onTrade(t); }

    Listener& listener_;
    OrderBook book_;
    std::uint64_t next_seq_ = 1;
    InstrumentConfig config_{};
    OrderId next_order_id_ = 1; // engine-assigned ids, only for accepted orders

    void onNewOrder(const NewOrder& n) {
        Order order{.id = 0,
                    .clientOrderId = n.client_order_id,
                    .price = n.price,
                    .timestamp = now(),
                    .originalQuantity = n.qty,
                    .remainingQuantity = n.qty,
                    .cumulativeFilledQuantity = 0,
                    .traderId = n.traderId,
                    .symbolId = n.symbolId,
                    .side = n.side,
                    .orderType = n.type,
                    .timeInForce = n.tif};

        if (const RejectReason r = validate(n, config_); r != RejectReason::None) {
            emit(report(order, ExecType::Rejected, 0, 0, r));
            return;
        }
        if (order.timeInForce == TimeInForce::FOK &&
            !book_.can_fill(order.side, order.price, order.orderType == OrderType::Market,
                            order.originalQuantity)) {
            emit(report(order, ExecType::Rejected, 0, 0, RejectReason::FokCannotFill));
            return;
        }

        order.id = next_order_id_++; // passed every check: give it an engine id
        emit(report(order, ExecType::New));
        match_and_rest(order);
    }

    void onModifyOrder(const ModifyOrder& m) {
        const Order* found = book_.find_order(m.orderId);
        if (!found) {
            Order stub{};
            stub.id = m.orderId;
            emit(report(stub, ExecType::Rejected, 0, 0, RejectReason::OrderNotFound));
            return;
        }

        Order order = *found; // copy so we can modify it

        if (m.newQty <= order.cumulativeFilledQuantity) {
            emit(report(order, ExecType::Rejected, 0, 0, RejectReason::InvalidModify));
            return;
        }

        // also need to check new price with validator
        const NewOrder probe{.client_order_id = order.id,
                             .price = m.newPrice,
                             .qty = m.newQty,
                             .symbolId = order.symbolId,
                             .traderId = order.traderId,
                             .side = order.side,
                             .type = order.orderType,
                             .tif = order.timeInForce};
        if (const RejectReason r = validate(probe, config_); r != RejectReason::None) {
            emit(report(order, ExecType::Rejected, 0, 0, r));
            return;
        }

        const bool samePrice = (m.newPrice == order.price);

        // first case: same price, smaller qty - change in place and keep priority
        if (samePrice && m.newQty < order.originalQuantity) {
            book_.reduce_quantity(order.id, m.newQty);
            emit(report(*book_.find_order(order.id), ExecType::Replaced));
            return;
        }

        // nothing changed, successful no-op
        if (samePrice && m.newQty == order.originalQuantity) {
            emit(report(order, ExecType::Replaced));
            return;
        }

        // second case: price change or qty increase - lose priority
        book_.cancel_order(order.id);
        order.price = m.newPrice;
        order.originalQuantity = m.newQty;
        order.remainingQuantity = m.newQty - order.cumulativeFilledQuantity;
        order.timestamp = now(); // new timestamp for new priority

        emit(report(order, ExecType::Replaced));
        match_and_rest(order);
    }

    void onCancelOrder(const CancelOrder& c) {
        const Order* found = book_.find_order(c.orderId);
        if (!found) {
            Order stub{};
            stub.id = c.orderId;
            emit(report(stub, ExecType::Rejected, 0, 0, RejectReason::OrderNotFound));
            return;
        }
        Order order = *found; // copy before cancel frees it
        book_.cancel_order(order.id);
        order.remainingQuantity = 0; // report leavesQty = 0
        emit(report(order, ExecType::Canceled));
    }

    ExecutionReport report(const Order& order, ExecType type, Quantity lastQty = 0, Price price = 0,
                           RejectReason reason = RejectReason::None) {
        return ExecutionReport{.seq = next_seq_++,
                               .orderId = order.id,
                               .clientOrderId = order.clientOrderId,
                               .price = (lastQty > 0) ? price : order.price,
                               .lastQty = lastQty,
                               .leavesQty = order.remainingQuantity,
                               .cumQty = order.cumulativeFilledQuantity,
                               .side = order.side,
                               .type = type,
                               .reason = reason};
    }

    static ExecType fill_type(const Order& order) {
        return order.isFilled() ? ExecType::Fill : ExecType::PartialFill;
    }

    // match the order against the book then rest/cancel whatever is left
    void match_and_rest(Order& order) {
        book_.match_order(order, [&](const Order& maker, Quantity qty, Price price) {
            emit(Trade{next_seq_++, maker.id, order.id, price, qty, order.side});
            emit(report(maker, fill_type(maker), qty, price));
            emit(report(order, fill_type(order), qty, price));
        });

        if (order.isFilled())
            return;
        if (order.orderType == OrderType::Limit && order.timeInForce == TimeInForce::GTC) {
            book_.add_order(order); // rests; the New/Replaced report was already sent
        } else {
            order.remainingQuantity = 0; // report leavesQty = 0
            emit(report(order, ExecType::Canceled)); // IOC / Market leftover
        }
    }
};

} // namespace lob
