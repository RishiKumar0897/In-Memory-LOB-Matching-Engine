// Human-writable CSV format, one message per line:
//   N,<client_order_id>,<B|S>,<L|M>,<GTC|IOC|FOK>,<price>,<qty>,<symbol>,<trader>
//   C,<order_id>
//   M,<order_id>,<new_price>,<new_qty>
// Prices are decimal text ("101.25"); they are converted to ticks with a TickSize.
// In files, blank lines and lines starting with '#' are skipped.
#pragma once

#include "lob/common/fixed_point.h"
#include "lob/protocol/messages.h"

#include <cstddef>
#include <cstdint>
#include <istream>
#include <string>
#include <string_view>
#include <vector>

namespace lob::csv {

enum class CsvError : std::uint8_t {
    None,
    Empty,
    WrongFieldCount,
    BadMsgType,
    BadNumber,
    BadSide,
    BadOrderType,
    BadTif,
    BadPrice,
};

struct CsvResult {
    Command cmd; // valid only when error == None
    CsvError error;
};

// Parse one line (no trailing newline needed; a trailing '\r' is ignored).
CsvResult parse_line(std::string_view line, TickSize tick);

// Turn a Command back into one CSV line (no newline).
std::string to_line(const Command& cmd, TickSize tick);

struct LoadResult {
    std::vector<Command> commands;
    CsvError error = CsvError::None;
    std::size_t error_line = 0; // 1-based line number of the first bad line
};

// Read a whole stream; stops at the first bad line.
LoadResult load(std::istream& in, TickSize tick);

} // namespace lob::csv