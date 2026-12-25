#include "fuzztest/fuzztest.h"
#include "gtest/gtest.h"
#include <cstddef>
#include <cstdint>
#include <string>

// An example function we want to fuzz test
bool IsPalindrome(const std::string &s)
{
    if (s.empty()) return true;
    std::size_t left = 0;
    std::size_t right = s.size() - 1;
    while (left < right) {
        if (s[left] != s[right]) return false;
        left++;
        right--;
    }
    return true;
}

// Property: Reversing a string and appending it to itself should always produce a palindrome
void ReversingAndAppendingCreatesPalindrome(const std::string &input)
{
    std::string reversed(input.rbegin(), input.rend());
    std::string candidate = input + reversed;
    EXPECT_TRUE(IsPalindrome(candidate));
}

FUZZ_TEST(PalindromeFuzzTest, ReversingAndAppendingCreatesPalindrome);

TEST(MyTestSuite, OnePlustTwoIsTwoPlusOne) { EXPECT_EQ(1 + 2, 2 + 1); }

// In 64 bits: two ints can overflow an int sum, which UBSan rightly stops under ctest.
void IntegerAdditionCommutes(int a, int b) { EXPECT_EQ(std::int64_t{ a } + b, std::int64_t{ b } + a); }
FUZZ_TEST(MyTestSuite, IntegerAdditionCommutes);
