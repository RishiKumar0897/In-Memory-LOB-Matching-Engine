#include "lob/protocol/csv_codec.h"

#include <array>
#include <charconv>
#include <type_traits>

namespace lob::csv {
namespace {

constexpr std::size_t kMaxFields = 9;

// Remove spaces/tabs/'\r' from both ends.
std::string_view trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.remove_suffix(1);
    return s;
}

// Split on ',' into `out`. Returns the field count, or kMaxFields + 1 if there are too many.
// string_view = a pointer + length into `line`, so nothing is copied or allocated.
std::size_t split(std::string_view line, std::array<std::string_view, kMaxFields>& out) {
    std::size_t n = 0;
    while (true) {
        if (n == kMaxFields) return kMaxFields + 1;
        const std::size_t comma = line.find(',');
        out[n++] = trim(line.substr(0, comma));
        if (comma == std::string_view::npos) return n;
        line.remove_prefix(comma + 1);
    }
}

// Whole-field integer parse. from_chars rejects signs on unsigned types and reports overflow.
template <typename T>
bool parse_int(std::string_view s, T& out) {
    if (s.empty()) return false;
    const char* end = s.data() + s.size();
    auto [ptr, ec] = std::from_chars(s.data(), end, out);
    return ec == std::errc{} && ptr == end;
}

bool parse_side(std::string_view s, Side& out) {
    if (s == "B") { out = Side::Buy; return true; }
    if (s == "S") { out = Side::Sell; return true; }
    return false;
}

bool parse_type(std::string_view s, OrderType& out) {
    if (s == "L") { out = OrderType::Limit; return true; }
    if (s == "M") { out = OrderType::Market; return true; }
    return false;
}

bool parse_tif(std::string_view s, TimeInForce& out) {
    if (s == "GTC") { out = TimeInForce::GTC; return true; }
    if (s == "IOC") { out = TimeInForce::IOC; return true; }
    if (s == "FOK") { out = TimeInForce::FOK; return true; }
    return false;
}

bool parse_price_field(std::string_view s, TickSize tick, Price& out) {
    const ParseResult r = parse_price_result(s, tick);
    if (!r.ok) return false;
    out = r.value;
    return true;
}

CsvResult fail(CsvError e) { return CsvResult{Command{}, e}; }

} // namespace

CsvResult parse_line(std::string_view line, TickSize tick) {
    line = trim(line);
    if (line.empty()) return fail(CsvError::Empty);

    std::array<std::string_view, kMaxFields> f{};
    const std::size_t n = split(line, f);

    if (f[0] == "N") {
        if (n != 9) return fail(CsvError::WrongFieldCount);
        NewOrder m{};
        if (!parse_int(f[1], m.client_order_id)) return fail(CsvError::BadNumber);
        if (!parse_side(f[2], m.side)) return fail(CsvError::BadSide);
        if (!parse_type(f[3], m.type)) return fail(CsvError::BadOrderType);
        if (!parse_tif(f[4], m.tif)) return fail(CsvError::BadTif);
        if (!parse_price_field(f[5], tick, m.price)) return fail(CsvError::BadPrice);
        if (!parse_int(f[6], m.qty)) return fail(CsvError::BadNumber);
        if (!parse_int(f[7], m.symbolId)) return fail(CsvError::BadNumber);
        if (!parse_int(f[8], m.traderId)) return fail(CsvError::BadNumber);
        return CsvResult{m, CsvError::None};
    }
    if (f[0] == "C") {
        if (n != 2) return fail(CsvError::WrongFieldCount);
        CancelOrder m{};
        if (!parse_int(f[1], m.orderId)) return fail(CsvError::BadNumber);
        return CsvResult{m, CsvError::None};
    }
    if (f[0] == "M") {
        if (n != 4) return fail(CsvError::WrongFieldCount);
        ModifyOrder m{};
        if (!parse_int(f[1], m.orderId)) return fail(CsvError::BadNumber);
        if (!parse_price_field(f[2], tick, m.newPrice)) return fail(CsvError::BadPrice);
        if (!parse_int(f[3], m.newQty)) return fail(CsvError::BadNumber);
        return CsvResult{m, CsvError::None};
    }
    return fail(CsvError::BadMsgType);
}

std::string to_line(const Command& cmd, TickSize tick) {
    // `if constexpr` picks a branch at compile time based on which type m is.
    return std::visit(
        [&](const auto& m) {
            using T = std::decay_t<decltype(m)>;
            std::string s;
            if constexpr (std::is_same_v<T, NewOrder>) {
                s += "N,";
                s += std::to_string(m.client_order_id);
                s += m.side == Side::Buy ? ",B" : ",S";
                s += m.type == OrderType::Limit ? ",L" : ",M";
                s += m.tif == TimeInForce::GTC   ? ",GTC"
                     : m.tif == TimeInForce::IOC ? ",IOC"
                                                 : ",FOK";
                s += ',';
                s += format_price(m.price, tick).view();
                s += ',' + std::to_string(m.qty);
                s += ',' + std::to_string(m.symbolId);
                s += ',' + std::to_string(m.traderId);
            } else if constexpr (std::is_same_v<T, CancelOrder>) {
                s += "C," + std::to_string(m.orderId);
            } else {
                s += "M," + std::to_string(m.orderId) + ',';
                s += format_price(m.newPrice, tick).view();
                s += ',' + std::to_string(m.newQty);
            }
            return s;
        },
        cmd);
}

LoadResult load(std::istream& in, TickSize tick) {
    LoadResult out;
    std::string line;
    std::size_t line_no = 0;
    while (std::getline(in, line)) {
        ++line_no;
        const std::string_view t = trim(line);
        if (t.empty() || t.front() == '#') continue;
        CsvResult r = parse_line(t, tick);
        if (r.error != CsvError::None) {
            out.error = r.error;
            out.error_line = line_no;
            return out;
        }
        out.commands.push_back(r.cmd);
    }
    return out;
}

} // namespace lob::csv