/*
  Copyright (c) 2026. Giulio Cocconi

  This program is free software: you can redistribute it and/or modify
  it under the terms of the GNU General Public License as published by
  the Free Software Foundation, either version 3 of the License, or
  (at your option) any later version.

  This program is distributed in the hope that it will be useful,
  but WITHOUT ANY WARRANTY; without even the implied warranty of
  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
  GNU General Public License for more details.

  You should have received a copy of the GNU General Public License
  along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#include "busValueArithmeticReference.hpp"
#include "tests.hpp"

#include <array>
#include <limits>
#include <random>
#include <vector>

namespace reference = SILICON::reference;

namespace {
constexpr std::array states{State::LOW, State::HIGH, State::UNKNOWN, State::ERROR,
                            State::HIGH_IMPEDANCE};

void expectArithmetic(const BusValue& a, const BusValue& b, bool product = true)
{
  EXPECT_EQ(a + b, reference::add(a, b));
  EXPECT_EQ(twosComplement(a), reference::negate(a));
  for (const auto sign : {Signedness::UNSIGNED, Signedness::SIGNED}) {
    EXPECT_EQ(compare(a, b, sign), reference::compare(a, b, sign));
    if (product && !a.empty() && !b.empty()) {
      EXPECT_EQ(multiply(a, b, sign), reference::multiply(a, b, sign));
    }
    if (!a.empty() && !b.empty()
        && !std::ranges::all_of(b, [](State s) { return s == State::LOW; })) {
      EXPECT_EQ(divide(a, b, sign), reference::divide(a, b, sign));
    }
  }
}
}  // namespace

TEST(PackedArithmeticTest, ExhaustiveSmallFiveStateValues)
{
  std::vector<BusValue> values{BusValue{}};
  std::size_t           patterns = 1;
  for (std::size_t width = 1; width <= 3; ++width) {
    patterns *= states.size();
    for (std::size_t pattern = 0; pattern < patterns; ++pattern) {
      BusValue value(width);
      auto     digits = pattern;
      for (std::size_t bit = 0; bit < width; ++bit) {
        value[bit] = states[digits % states.size()];
        digits /= states.size();
      }
      values.push_back(value);
    }
  }
  for (const auto& a : values)
    for (const auto& b : values)
      expectArithmetic(a, b);
}

TEST(PackedArithmeticTest, RandomValuesAcrossEveryWordAndTailBoundary)
{
  std::mt19937 random(0xADD23);
  for (std::size_t width = 0; width < 260; ++width) {
    SCOPED_TRACE(width);
    for (int kind = 0; kind < 3; ++kind) {
      BusValue a(width), b(random() % 270);
      a.reserve(1024);
      b.reserve(2048);
      for (std::size_t bit = 0; bit < a.size(); ++bit)
        a[bit] = states[random() % (kind == 1 ? states.size() : 2)];
      for (std::size_t bit = 0; bit < b.size(); ++bit)
        b[bit] = states[random() % (kind == 1 ? states.size() : 2)];
      if (kind == 2 && !a.empty())
        a[random() % a.size()] = State::UNKNOWN;
      expectArithmetic(a, b, width < 70 || width % 64 == 1);
    }
  }
}

TEST(PackedArithmeticTest, CarriesCrossWordsAndRecoverAfterUnknowns)
{
  for (const std::size_t width : {63, 64, 65, 127, 128, 129, 256, 1024, 4097}) {
    SCOPED_TRACE(width);
    BusValue a(width, State::HIGH), b(width);
    b.front() = State::HIGH;
    expectArithmetic(a, b, false);
    a.assign(width, State::LOW);
    expectArithmetic(a, b, false);
    a.assign(width, State::UNKNOWN);
    expectArithmetic(a, b, false);
    a.assign(width, State::LOW);
    for (const State state : {State::UNKNOWN, State::HIGH_IMPEDANCE, State::ERROR}) {
      for (const std::size_t bit : {std::size_t{0}, width / 2, width - 1}) {
        a[bit] = state;
        expectArithmetic(a, b, false);
        a[bit] = State::LOW;
      }
    }
    // Both operands have equal upper words, so comparison must scan downwards.
    a.back() = b.back() = State::HIGH;
    expectArithmetic(a, b, false);
    for (const auto sign : {Signedness::UNSIGNED, Signedness::SIGNED}) {
      const auto integer = reference::toInteger(b, sign);
      EXPECT_EQ(integerFromBusValue(b, sign), integer);
      EXPECT_EQ(busValueFromInteger(integer, width),
                reference::fromInteger(integer, width));
      EXPECT_EQ(busValueFromInteger(-integer, width),
                reference::fromInteger(-integer, width));
      const BigInt oversized = (BigInt{1} << (width + 67)) + integer;
      EXPECT_EQ(busValueFromInteger(oversized, width),
                reference::fromInteger(oversized, width));
      EXPECT_EQ(busValueFromInteger(-oversized, width),
                reference::fromInteger(-oversized, width));
    }
  }
}

TEST(PackedArithmeticTest, PlaneShiftsPreserveFiveStatesAndSignedFill)
{
  std::mt19937 random(0x5A1F7);
  for (std::size_t width = 0; width < 195; ++width) {
    BusValue value(width);
    value.reserve(1024);
    for (auto bit : value)
      bit = states[random() % states.size()];
    for (const auto sign : {Signedness::UNSIGNED, Signedness::SIGNED}) {
      for (const std::ptrdiff_t amount :
           {-257, -129, -128, -65, -64, -63, -1, 0, 1, 63, 64, 65, 128, 129, 257}) {
        SCOPED_TRACE(width);
        SCOPED_TRACE(amount);
        EXPECT_EQ(shift(value, amount, sign), reference::shift(value, amount, sign));
      }
      if (!value.empty()) {
        for (const State state : states) {
          value.back() = state;
          EXPECT_EQ(shift(value, std::numeric_limits<std::ptrdiff_t>::max(), sign),
                    BusValue(width, sign == Signedness::SIGNED ? state : State::LOW));
          EXPECT_EQ(shift(value, std::numeric_limits<std::ptrdiff_t>::min(), sign),
                    BusValue(width));
        }
      }
    }
  }
}

TEST(PackedArithmeticTest, IntegerConversionsKeepWidthSignAndValidation)
{
  std::mt19937 random(0xC0FFEE);
  for (std::size_t width = 0; width < 260; ++width) {
    BusValue value(width);
    value.reserve(1024);
    for (auto bit : value)
      bit = random() % 2 ? State::HIGH : State::LOW;
    for (const auto sign : {Signedness::UNSIGNED, Signedness::SIGNED}) {
      EXPECT_EQ(integerFromBusValue(value, sign), reference::toInteger(value, sign));
      const auto integer = reference::toInteger(value, sign);
      for (const std::size_t target : {std::size_t{0}, std::size_t{1}, width, width + 67})
        EXPECT_EQ(busValueFromInteger(integer, target),
                  reference::fromInteger(integer, target));
    }
    if (!value.empty()) {
      for (const auto state : {State::UNKNOWN, State::ERROR}) {
        value.back() = state;
        EXPECT_THROW((void)integerFromBusValue(value), std::invalid_argument);
      }
    }
  }
}
