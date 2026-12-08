#include "lob/protocol/csv_codec.h"
#include <gtest/gtest.h>

#include <sstream>

namespace {
constexpr lob::TickSize kTick{1, 2}; // 0.01
}

TEST(WireCsv, ParsesNewOrder) {
    const auto r = lob::csv::parse_line("N,1,B,L,GTC,101.25,100,7,3", kTick);
    ASSERT_EQ(r.error, lob::csv::CsvError::None);
    const lob::NewOrder expected{.client_order_id = 1,
                                 .price = 10125,
                                 .qty = 100,
                                 .symbolId = 7,
                                 .traderId = 3,
                                 .side = lob::Side::Buy,
                                 .type = lob::OrderType::Limit,
                                 .tif = lob::TimeInForce::GTC};
    EXPECT_EQ(r.cmd, lob::Command{expected});
}

TEST(WireCsv, ParsesCancelAndModify) {
    EXPECT_EQ(lob::csv::parse_line("C,42", kTick).cmd, lob::Command{lob::CancelOrder{.orderId = 42}});
    // Build it first: commas inside {...} would confuse the EXPECT_EQ macro.
    const lob::ModifyOrder modify{.orderId = 42, .newPrice = 10550, .newQty = 5};
    EXPECT_EQ(lob::csv::parse_line("M,42,105.50,5", kTick).cmd, lob::Command{modify});
}

TEST(WireCsv, ReportsEachError) {
    using E = lob::csv::CsvError;
    EXPECT_EQ(lob::csv::parse_line("", kTick).error, E::Empty);
    EXPECT_EQ(lob::csv::parse_line("X,1", kTick).error, E::BadMsgType);
    EXPECT_EQ(lob::csv::parse_line("N,1,B,L,GTC,101.25,100", kTick).error, E::WrongFieldCount);
    EXPECT_EQ(lob::csv::parse_line("N,1,B,L,GTC,101.25,100,7,3,9", kTick).error, E::WrongFieldCount);
    EXPECT_EQ(lob::csv::parse_line("N,abc,B,L,GTC,101.25,100,7,3", kTick).error, E::BadNumber);
    EXPECT_EQ(lob::csv::parse_line("N,1,X,L,GTC,101.25,100,7,3", kTick).error, E::BadSide);
    EXPECT_EQ(lob::csv::parse_line("N,1,B,X,GTC,101.25,100,7,3", kTick).error, E::BadOrderType);
    EXPECT_EQ(lob::csv::parse_line("N,1,B,L,DAY,101.25,100,7,3", kTick).error, E::BadTif);
    EXPECT_EQ(lob::csv::parse_line("N,1,B,L,GTC,101.255,100,7,3", kTick).error, E::BadPrice);
    EXPECT_EQ(lob::csv::parse_line("N,1,B,L,GTC,101.25,-5,7,3", kTick).error, E::BadNumber);
    EXPECT_EQ(lob::csv::parse_line("C,1,2", kTick).error, E::WrongFieldCount);
}

TEST(WireCsv, ToLineRoundTrips) {
    for (const char* line : {"N,1,B,L,GTC,101.25,100,7,3", "N,2,S,M,IOC,0.00,50,7,4", "C,42",
                             "M,42,105.50,5"}) {
        const auto r = lob::csv::parse_line(line, kTick);
        ASSERT_EQ(r.error, lob::csv::CsvError::None) << line;
        EXPECT_EQ(lob::csv::to_line(r.cmd, kTick), line);
    }
}

TEST(WireCsv, LoadSkipsCommentsAndReportsLineNumbers) {
    std::istringstream good("# a resting bid, then a cross\n"
                            "N,1,B,L,GTC,101.25,100,7,3\n"
                            "\n"
                            "N,2,S,L,GTC,101.00,40,7,4\r\n");
    const auto ok = lob::csv::load(good, kTick);
    EXPECT_EQ(ok.error, lob::csv::CsvError::None);
    EXPECT_EQ(ok.commands.size(), 2u);

    std::istringstream bad("C,1\nC,oops\n");
    const auto err = lob::csv::load(bad, kTick);
    EXPECT_EQ(err.error, lob::csv::CsvError::BadNumber);
    EXPECT_EQ(err.error_line, 2u);
}