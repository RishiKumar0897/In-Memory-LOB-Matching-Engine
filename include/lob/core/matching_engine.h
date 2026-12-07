#pragma once
#include "lob/core/listener.h"
#include "lob/core/order_book.h"
#include "lob/protocol/messages.h"

namespace lob {
template <EngineListener Listener>
class MatchingEngine {
public: 
    explicit MatchingEngine(Listener& listener) : listener_(listener) {}

    //every heandler returns void
    // results go out through listener_


    const OrderBook& book() const { return book_; }

private:
    void emit(const ExecutionReport& er) { listener_.onExecutionReport(er); }
    void emit(const Trade& t) { listener_.onTrade(t); }


    Listener& listener_;
    OrderBook book_;
    std::uint64_t next_seq_ = 1;

};
}