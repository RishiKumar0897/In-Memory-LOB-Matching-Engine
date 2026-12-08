# One test binary for all unit tests; add new test files here.
add_executable(lob_tests
  unit/test_order_book.cpp
  unit/test_matching_engine.cpp
  unit/test_fixed_point.cpp
  unit/test_time.cpp
  unit/test_message_protocol.cpp
  unit/test_execution_report.cpp
  unit/test_validator.cpp
  unit/test_recording_listener.cpp
  unit/test_wire_binary.cpp
  unit/test_wire_csv.cpp
)
# gtest_main supplies main(), which runs every TEST.
target_link_libraries(lob_tests PRIVATE lob lob_warnings GTest::gtest_main)
target_include_directories(lob_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/support)


# Registers each TEST with ctest individually.
include(GoogleTest)
gtest_discover_tests(lob_tests)
