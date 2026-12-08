#include "lob/protocol/binary_codec.h"
#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <cstring>

namespace {
lob::NewOrder sample_new() {
    return lob::NewOrder{.client_order_id = 1,
                         .price = 10125, // 101.25 at tick 0.01
                         .qty = 100,
                         .symbolId = 7,
                         .traderId = 3,
                         .side = lob::Side::Buy,
                         .type = lob::OrderType::Limit,
                         .tif = lob::TimeInForce::GTC};
}
} // namespace

// Exact bytes, written by hand. A round trip can't catch a wrong offset or
// byte order (encode and decode would be wrong the same way); this can.
TEST(WireBinary, NewOrderGoldenBytes) {
    const std::array<std::uint8_t, 32> expected{
        0x4E,                                           // 'N'
        0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // id 1
        0x8D, 0x27, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // price 10125 = 0x278D
        0x64, 0x00, 0x00, 0x00,                         // qty 100
        0x07, 0x00, 0x00, 0x00,                         // symbol 7
        0x03, 0x00, 0x00, 0x00,                         // trader 3
        0x00, 0x00, 0x00};                              // Buy, Limit, GTC
    std::array<std::byte, 64> buf{};
    ASSERT_EQ(lob::wire::encode(lob::Command{sample_new()}, buf), 32u);
    EXPECT_EQ(std::memcmp(buf.data(), expected.data(), expected.size()), 0);
}

TEST(WireBinary, RoundTripsEveryMessage) {
    const std::array<lob::Command, 4> cmds{
        lob::Command{sample_new()},
        lob::Command{lob::NewOrder{.client_order_id = 2, .price = -5, .qty = 1, .symbolId = 1,
                                   .traderId = 9, .side = lob::Side::Sell,
                                   .type = lob::OrderType::Market,
                                   .tif = lob::TimeInForce::FOK}},
        lob::Command{lob::CancelOrder{.orderId = 42}},
        lob::Command{lob::ModifyOrder{.orderId = 42, .newPrice = 10500, .newQty = 5}},
    };
    for (const auto& cmd : cmds) {
        std::array<std::byte, 64> buf{};
        const std::size_t n = lob::wire::encode(cmd, buf);
        ASSERT_GT(n, 0u);
        const auto r = lob::wire::decode(std::span<const std::byte>(buf.data(), n));
        ASSERT_EQ(r.error, lob::wire::DecodeError::None);
        EXPECT_EQ(r.consumed, n);
        EXPECT_EQ(r.cmd, cmd); // uses the defaulted operator==
    }
}

TEST(WireBinary, EncodeFailsWhenBufferTooSmall) {
    std::array<std::byte, 31> small{};
    EXPECT_EQ(lob::wire::encode(lob::Command{sample_new()}, small), 0u);
}

TEST(WireBinary, TruncatedInputNeedsMoreData) {
    std::array<std::byte, 64> buf{};
    const std::size_t n = lob::wire::encode(lob::Command{sample_new()}, buf);
    for (std::size_t len = 0; len < n; ++len) {
        const auto r = lob::wire::decode(std::span<const std::byte>(buf.data(), len));
        EXPECT_EQ(r.error, lob::wire::DecodeError::NeedMoreData) << "len=" << len;
    }
}

TEST(WireBinary, RejectsUnknownTypeAndBadEnums) {
    std::array<std::byte, 64> buf{};
    lob::wire::encode(lob::Command{sample_new()}, buf);

    auto bad_type = buf;
    bad_type[0] = std::byte{'X'};
    EXPECT_EQ(lob::wire::decode(bad_type).error, lob::wire::DecodeError::UnknownType);

    auto bad_side = buf;
    bad_side[29] = std::byte{7};
    EXPECT_EQ(lob::wire::decode(bad_side).error, lob::wire::DecodeError::BadEnum);
}

// Several messages back to back in one buffer, like a recorded order stream.
TEST(WireBinary, DecodesAStream) {
    std::array<std::byte, 128> buf{};
    std::size_t used = 0;
    used += lob::wire::encode(lob::Command{sample_new()}, std::span(buf).subspan(used));
    used += lob::wire::encode(lob::Command{lob::CancelOrder{.orderId = 1}},
                              std::span(buf).subspan(used));

    std::span<const std::byte> rest(buf.data(), used);
    int count = 0;
    while (!rest.empty()) {
        const auto r = lob::wire::decode(rest);
        ASSERT_EQ(r.error, lob::wire::DecodeError::None);
        rest = rest.subspan(r.consumed);
        ++count;
    }
    EXPECT_EQ(count, 2);
}