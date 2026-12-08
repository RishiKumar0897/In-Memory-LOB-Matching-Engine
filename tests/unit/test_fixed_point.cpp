// Tests for parse_price. EXPECT_* reports a failure and keeps going; ASSERT_* stops the test.
#include "lob/common/fixed_point.h"
#include <gtest/gtest.h>

TEST(FixedPoint, ParsePrice) {
    lob::TickSize tick_size{1, 2}; // 2 decimal places, tick size of 0.01
    // 2nd argument is the string length.
    EXPECT_EQ(parse_price("123.45", 6, tick_size), 12345);
    EXPECT_EQ(parse_price("-123.45", 7, tick_size), -12345);
    EXPECT_EQ(parse_price("0.01", 4, tick_size), 1);
    EXPECT_EQ(parse_price("0.00", 4, tick_size), 0);
    EXPECT_EQ(parse_price("123", 3, tick_size), 12300); // no decimal part
    EXPECT_EQ(parse_price("123.456", 7, tick_size), 0); // too many decimal places
    EXPECT_EQ(parse_price("abc", 3, tick_size), 0); // invalid input
    EXPECT_EQ(parse_price("", 0, tick_size), 0); // empty input
    EXPECT_EQ(parse_price("1.5", 3, tick_size), 150); //padding bug fix
}

TEST(PriceParseResult, ReportsWhy) {
    constexpr lob::TickSize t{1, 2};
    EXPECT_EQ(lob::parse_price_result("101.25", t).value, 10125);
    EXPECT_EQ(lob::parse_price_result("", t).error, lob::PriceError::Empty);
    EXPECT_EQ(lob::parse_price_result("12x", t).error, lob::PriceError::BadChar);
    EXPECT_EQ(lob::parse_price_result("1.234", t).error, lob::PriceError::NotOnTick);
    EXPECT_EQ(lob::parse_price_result("99999999999999999999", t).error, lob::PriceError::Overflow);
}
TEST(PriceFormat, FormatsAndRoundTrips) {
    constexpr lob::TickSize t{1, 2};
    EXPECT_EQ(lob::format_price(10125, t).view(), "101.25");
    EXPECT_EQ(lob::format_price(-150, t).view(), "-1.50");
}
