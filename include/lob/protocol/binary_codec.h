#pragma once

#include "lob/protocol/messages.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <type_traits>
#include <variant>

namespace lob::wire {
enum class MsgType : std::uint8_t {
    NewOrder = 'N',
    CancelOrder = 'C',
    ModifyOrder = 'M',
};

inline constexpr std::size_t kNewOrderSize = 32;
inline constexpr std::size_t kCancelOrderSize = 9;
inline constexpr std::size_t kModifyOrderSize = 21;

template <typename T>
inline void store_le(std::byte* p, T v) noexcept {
    static_assert(std::is_integral_v<T>);
    using U = std::make_unsigned_t<T>;
    auto u = static_cast<U>(v);
    for (std::size_t i = 0; i < sizeof(T); ++i) {
        p[i] = std::byte(u & 0xFF);
        u = static_cast<U>(u >> 8);
    }
}

// read a little-endian value back
template <typename T>
inline T load_le(const std::byte* p) noexcept {
    static_assert(std::is_integral_v<T>);
    using U = std::make_unsigned_t<T>;
    U u = 0;
    for (std::size_t i = 0; i < sizeof(T); ++i) {
        u = static_cast<U>(u | (static_cast<U>(std::to_integer<std::uint8_t>(p[i])) << (8 * i)));
    }
    return static_cast<T>(u);
}

inline std::size_t encode(const NewOrder& n, std::span<std::byte> out) noexcept {
    if (out.size() < kNewOrderSize) {
        return 0;
    }
    std::byte* p = out.data();
    p[0] = static_cast<std::byte>(MsgType::NewOrder);
    store_le(p + 1, n.client_order_id);
    store_le(p + 9, n.price);
    store_le(p + 17, n.qty);
    store_le(p + 21, n.symbolId);
    store_le(p + 25, n.traderId);
    store_le(p + 29, static_cast<std::uint8_t>(n.side));
    store_le(p + 30, static_cast<std::uint8_t>(n.type));
    store_le(p + 31, static_cast<std::uint8_t>(n.tif));
    return kNewOrderSize;
}

inline std::size_t encode(const CancelOrder& m, std::span<std::byte> out) noexcept {
    if (out.size() < kCancelOrderSize)
        return 0;
    std::byte* p = out.data();
    p[0] = static_cast<std::byte>(MsgType::CancelOrder);
    store_le(p + 1, m.orderId);
    return kCancelOrderSize;
}

inline std::size_t encode(const ModifyOrder& m, std::span<std::byte> out) noexcept {
    if (out.size() < kModifyOrderSize)
        return 0;
    std::byte* p = out.data();
    p[0] = static_cast<std::byte>(MsgType::ModifyOrder);
    store_le(p + 1, m.orderId);
    store_le(p + 9, m.newPrice);
    store_le(p + 17, m.newQty);
    return kModifyOrderSize;
}

inline std::size_t encode(const Command& cmd, std::span<std::byte> out) {
    return std::visit([&](const auto& m) { return encode(m, out); }, cmd);
}

// ---- decode ----

enum class DecodeError : std::uint8_t {
    None,
    NeedMoreData, // buffer ends before the message does; wait for more bytes
    UnknownType,  // first byte isn't 'N', 'C' or 'M'
    BadEnum,      // side/type/tif byte out of range
};

struct DecodeResult {
    Command cmd;          // valid only when error == None
    std::size_t consumed; // bytes used; advance your buffer by this much
    DecodeError error;
};

inline DecodeResult decode(std::span<const std::byte> in) noexcept {
    auto fail = [](DecodeError e) { return DecodeResult{Command{}, 0, e}; };
    if (in.empty())
        return fail(DecodeError::NeedMoreData);
    const std::byte* p = in.data();

    switch (static_cast<MsgType>(std::to_integer<std::uint8_t>(p[0]))) {
    case MsgType::NewOrder: {
        if (in.size() < kNewOrderSize)
            return fail(DecodeError::NeedMoreData);
        const auto side = load_le<std::uint8_t>(p + 29);
        const auto type = load_le<std::uint8_t>(p + 30);
        const auto tif = load_le<std::uint8_t>(p + 31);
        // Never cast an unchecked byte to an enum: 7 is not a valid Side.
        if (side > static_cast<std::uint8_t>(Side::Sell) ||
            type > static_cast<std::uint8_t>(OrderType::Market) ||
            tif > static_cast<std::uint8_t>(TimeInForce::FOK)) {
            return fail(DecodeError::BadEnum);
        }
        NewOrder m{.client_order_id = load_le<OrderId>(p + 1),
                   .price = load_le<Price>(p + 9),
                   .qty = load_le<Quantity>(p + 17),
                   .symbolId = load_le<SymbolId>(p + 21),
                   .traderId = load_le<TraderId>(p + 25),
                   .side = static_cast<Side>(side),
                   .type = static_cast<OrderType>(type),
                   .tif = static_cast<TimeInForce>(tif)};
        return DecodeResult{m, kNewOrderSize, DecodeError::None};
    }
    case MsgType::CancelOrder: {
        if (in.size() < kCancelOrderSize)
            return fail(DecodeError::NeedMoreData);
        return DecodeResult{CancelOrder{.orderId = load_le<OrderId>(p + 1)}, kCancelOrderSize,
                            DecodeError::None};
    }
    case MsgType::ModifyOrder: {
        if (in.size() < kModifyOrderSize)
            return fail(DecodeError::NeedMoreData);
        ModifyOrder m{.orderId = load_le<OrderId>(p + 1),
                      .newPrice = load_le<Price>(p + 9),
                      .newQty = load_le<Quantity>(p + 17)};
        return DecodeResult{m, kModifyOrderSize, DecodeError::None};
    }
    }
    return fail(DecodeError::UnknownType);
}

} // namespace lob::wire