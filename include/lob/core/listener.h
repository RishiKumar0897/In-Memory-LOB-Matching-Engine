#pragma once
#include <concepts>
#include "lob/protocol/execution_report.h"

namespace lob {
    template <class L>
    concept EngineListener = requires(L& l, const ExecutionReport& er, const Trade& t) {
        { l.onExecutionReport(er) } -> std::same_as<void>;
        { l.onTrade(t) } -> std::same_as<void>;
    };

    //ignores every event, useful for benchmarks 
    struct NullListener {
        void onExecutionReport(const ExecutionReport&) noexcept {}
        void onTrade(const Trade&) noexcept {}
    };
}

