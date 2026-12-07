#pragma once
#include <variant>
#include <vector>
#include "lob/core/listener.h"

namespace lob::test {
    struct RecordingListener {
        std::vector<ExecutionReport> execution_reports;
        std::vector<Trade> trades;

        //every event is in arrival order 
        //tests can check interleaving of events

        std::vector<std::variant<ExecutionReport, Trade>> events;

        void onExecutionReport(const ExecutionReport& er) noexcept {
            execution_reports.push_back(er);
            events.push_back(er);
        }
        void onTrade(const Trade& t) noexcept {
            trades.push_back(t);
            events.push_back(t);
        }
        void clear() noexcept {
            execution_reports.clear();
            trades.clear();
            events.clear();
        }
    };
    static_assert(EngineListener<RecordingListener>);
}