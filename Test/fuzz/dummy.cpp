#include <cstdint>

#include "fuzztest/fuzztest.h"
#include "gtest/gtest.h"

TEST(MyTestSuite, OnePlustTwoIsTwoPlusOne) { EXPECT_EQ(1 + 2, 2 + 1); }

// In 64 bits: two ints can overflow an int sum, which UBSan rightly stops under ctest.
void IntegerAdditionCommutes(int a, int b) { EXPECT_EQ(std::int64_t{ a } + b, std::int64_t{ b } + a); }
FUZZ_TEST(MyTestSuite, IntegerAdditionCommutes);