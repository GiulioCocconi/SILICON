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

#include <algorithm>
#include <concepts>
#include <core/busValueArithmetic.hpp>
#include <core/packedBits.hpp>
#include <functional>
#include <gtest/gtest.h>
#include <random>

using namespace SILICON::core;
using namespace SILICON::core::detail;

TEST(PackedBitsTest, RangeCopyPreservesSurroundingBitsAtEveryAlignment)
{
  std::mt19937_64     random(230);
  std::array<Word, 6> source;
  std::ranges::generate(source, std::ref(random));
  for (std::size_t from = 0; from < wordBits; ++from)
    for (std::size_t to = 0; to < wordBits; ++to)
      for (std::size_t length : {0, 1, 63, 64, 65, 129}) {
        std::array<Word, 6> target;
        std::ranges::generate(target, std::ref(random));
        auto expected = target;
        for (std::size_t bit = 0; bit < length; ++bit) {
          const auto mask = Word{1} << ((to + bit) % wordBits);
          const bool set =
              (source[(from + bit) / wordBits] >> ((from + bit) % wordBits)) & 1;
          auto& word = expected[(to + bit) / wordBits];
          word       = (word & ~mask) | (set ? mask : 0);
        }
        copyRange(source, target, from, to, length);
        ASSERT_EQ(target, expected);
      }
}

TEST(PackedBitsTest, FillTailPreservesPrefixAndClearsPadding)
{
  for (std::size_t first = 0; first < 129; ++first)
    for (std::size_t last = first + 1; last < 193; ++last)
      for (Word fill : {Word{0}, allBits}) {
        std::array<Word, 4> target{allBits, allBits, allBits, allBits};
        fillTail(target, first, last, fill);
        for (std::size_t bit = 0; bit < 256; ++bit) {
          const bool expected =
              bit < first || bit >= ((last + 63) / 64) * 64 || (bit < last && fill != 0);
          ASSERT_EQ(bool((target[bit / wordBits] >> (bit % wordBits)) & 1), expected);
        }
      }
}

TEST(LogicWordTest, ClassificationExcludesReservedEncodings)
{
  for (unsigned raw = 0; raw < 8; ++raw) {
    const auto      state = static_cast<State>(raw);
    const LogicWord word{stateFill(state, Plane::nonBinary),
                         stateFill(state, Plane::special),
                         stateFill(state, Plane::value)};
    EXPECT_EQ(word.errors(), state == State::ERROR ? allBits : 0);
    EXPECT_EQ(word.unknownOrFloating(),
              (state == State::UNKNOWN || state == State::HIGH_IMPEDANCE) ? allBits : 0);
  }
}

TEST(LogicWordTest, ScalarAndPackedOperatorsMatchTruthTables)
{
  using enum State;
  constexpr std::array states{LOW, HIGH, UNKNOWN, ERROR, HIGH_IMPEDANCE};
  constexpr State      andTable[5][5] = {{LOW, LOW, LOW, ERROR, LOW},
                                         {LOW, HIGH, UNKNOWN, ERROR, UNKNOWN},
                                         {LOW, UNKNOWN, UNKNOWN, ERROR, UNKNOWN},
                                         {ERROR, ERROR, ERROR, ERROR, ERROR},
                                         {LOW, UNKNOWN, UNKNOWN, ERROR, UNKNOWN}};
  constexpr State      orTable[5][5]  = {{LOW, HIGH, UNKNOWN, ERROR, UNKNOWN},
                                         {HIGH, HIGH, HIGH, ERROR, HIGH},
                                         {UNKNOWN, HIGH, UNKNOWN, ERROR, UNKNOWN},
                                         {ERROR, ERROR, ERROR, ERROR, ERROR},
                                         {UNKNOWN, HIGH, UNKNOWN, ERROR, UNKNOWN}};
  constexpr State      xorTable[5][5] = {{LOW, HIGH, UNKNOWN, ERROR, UNKNOWN},
                                         {HIGH, LOW, UNKNOWN, ERROR, UNKNOWN},
                                         {UNKNOWN, UNKNOWN, UNKNOWN, ERROR, UNKNOWN},
                                         {ERROR, ERROR, ERROR, ERROR, ERROR},
                                         {UNKNOWN, UNKNOWN, UNKNOWN, ERROR, UNKNOWN}};
  constexpr std::array notTable{HIGH, LOW, UNKNOWN, ERROR, UNKNOWN};

  LogicWord a{}, b{};
  for (std::size_t bit = 0; bit < wordBits; ++bit) {
    const auto i     = (bit / states.size()) % states.size();
    const auto j     = bit % states.size();
    const auto mask  = Word{1} << bit;
    const auto left  = LogicWord::fromState(states[i]);
    const auto right = LogicWord::fromState(states[j]);
    EXPECT_EQ(left.stateAt(bit), states[i]);
    a.nonBinary |= left.nonBinary & mask;
    a.special |= left.special & mask;
    a.value |= left.value & mask;
    b.nonBinary |= right.nonBinary & mask;
    b.special |= right.special & mask;
    b.value |= right.value & mask;

    EXPECT_EQ(states[i] && states[j], andTable[i][j]);
    EXPECT_EQ(states[i] || states[j], orTable[i][j]);
    EXPECT_EQ(states[i] ^ states[j], xorTable[i][j]);
    EXPECT_EQ(!states[i], notTable[i]);
  }

  const auto andResult = a & b;
  const auto orResult  = a | b;
  const auto xorResult = a ^ b;
  const auto notResult = a.inverted();
  for (std::size_t bit = 0; bit < wordBits; ++bit) {
    const auto i = (bit / states.size()) % states.size();
    const auto j = bit % states.size();
    EXPECT_EQ(andResult.stateAt(bit), andTable[i][j]);
    EXPECT_EQ(orResult.stateAt(bit), orTable[i][j]);
    EXPECT_EQ(xorResult.stateAt(bit), xorTable[i][j]);
    EXPECT_EQ(notResult.stateAt(bit), notTable[i]);
  }
}

TEST(PackedBitsTest, WordCountRoundsUpPartialWords)
{
  for (const auto& [size, words] : {std::pair{std::size_t{0}, std::size_t{0}},
                                    std::pair{std::size_t{1}, std::size_t{1}},
                                    std::pair{std::size_t{63}, std::size_t{1}},
                                    std::pair{std::size_t{64}, std::size_t{1}},
                                    std::pair{std::size_t{65}, std::size_t{2}},
                                    std::pair{std::size_t{128}, std::size_t{2}},
                                    std::pair{std::size_t{129}, std::size_t{3}},
                                    std::pair{std::size_t{1024}, std::size_t{16}}})
    EXPECT_EQ(wordsForBits(size), words);
}

TEST(PackedBitsTest, ExtractReadsFinalPartialWordWithoutSentinel)
{
  const std::array<Word, 2> source{0xABCD1234567890EF, 0x13579BDF2468ACE0};
  for (std::size_t offset = 0; offset < 128; ++offset)
    for (std::size_t length = 1; length <= std::min(wordBits, 128 - offset); ++length) {
      Word expected = 0;
      for (std::size_t bit = 0; bit < length; ++bit)
        expected |=
            ((source[(offset + bit) / wordBits] >> ((offset + bit) % wordBits)) & 1)
            << bit;
      EXPECT_EQ(extract(source, offset, length) & tailMask(length), expected);
    }
}

template <class View>
concept WritableLogicPlanes = requires(View view) { view.set(0, LogicWord{}); };

static_assert(std::copyable<LogicPlanes>);
static_assert(std::copyable<ConstLogicPlanes>);
static_assert(std::convertible_to<LogicPlanes, ConstLogicPlanes>);
static_assert(!std::convertible_to<ConstLogicPlanes, LogicPlanes>);
static_assert(WritableLogicPlanes<LogicPlanes>);
static_assert(!WritableLogicPlanes<ConstLogicPlanes>);

TEST(LogicPlanesTest, ExposesWordsAndPropagatesConstness)
{
  std::array<Word, 2> nonBinary{allBits, 0};
  std::array<Word, 2> special{0, allBits};
  std::array<Word, 2> value{allBits, 0};
  LogicPlanes         planes{nonBinary, special, value};
  EXPECT_EQ(planes.size(), 2);
  EXPECT_EQ(planes[Plane::nonBinary].data(), nonBinary.data());
  const auto second = planes[std::size_t{1}];
  EXPECT_EQ(second.nonBinary, 0);
  EXPECT_EQ(second.special, allBits);
  EXPECT_EQ(second.value, 0);
  planes.set(1, LogicWord{allBits, 0, allBits});
  EXPECT_EQ(nonBinary[1], allBits);
  EXPECT_EQ(special[1], 0);
  EXPECT_EQ(value[1], allBits);
  const auto             copied      = planes;
  const ConstLogicPlanes constPlanes = copied;
  static_assert(
      std::same_as<decltype(constPlanes[Plane::nonBinary]), std::span<const Word>>);
  static_assert(std::same_as<decltype(planes[Plane::nonBinary]), std::span<Word>>);
  const auto constSecond = constPlanes[std::size_t{1}];
  EXPECT_EQ(constSecond.nonBinary, allBits);
  EXPECT_EQ(constSecond.special, 0);
  EXPECT_EQ(constSecond.value, allBits);
}

TEST(PackedBitsTest, DecodeStateInvertsEveryEncodingAtEveryBit)
{
  for (const auto state : {State::LOW, State::HIGH, State::UNKNOWN, State::ERROR,
                           static_cast<State>(0b101)}) {
    for (const auto bit : {std::size_t{0}, std::size_t{1}, std::size_t{63}}) {
      const auto mask      = Word{1} << bit;
      const auto nonBinary = stateFill(state, Plane::nonBinary) & mask;
      const auto special   = stateFill(state, Plane::special) & mask;
      const auto value     = stateFill(state, Plane::value) & mask;
      EXPECT_EQ(decodeState(nonBinary, special, value, bit), state);
    }
  }
}

TEST(PackedBitsTest, ShiftsPreserveRawEncodingsAtEveryDistance)
{
  for (const std::size_t size : {1, 2, 63, 64, 65, 127, 128, 129}) {
    BusValue source(size);
    for (std::size_t bit = 0; bit < size; ++bit)
      source[bit] = static_cast<State>(bit % 8);
    for (const auto filler :
         {State::LOW, State::HIGH, State::UNKNOWN, State::HIGH_IMPEDANCE, State::ERROR}) {
      source.back() = filler;
      for (auto amount = -static_cast<std::ptrdiff_t>(size) + 1;
           amount < static_cast<std::ptrdiff_t>(size); ++amount) {
        const auto result = shift(source, amount, Signedness::SIGNED);
        for (std::size_t bit = 0; bit < size; ++bit) {
          const auto  from     = static_cast<std::ptrdiff_t>(bit) + amount;
          const State expected = from >= 0 && from < static_cast<std::ptrdiff_t>(size)
                                     ? static_cast<State>(source[from])
                                 : amount > 0 ? filler
                                              : State::LOW;
          ASSERT_EQ(result[bit], expected) << "amount=" << amount << " bit=" << bit;
        }
        const auto view = BusValueAccess::planes(result);
        for (const auto plane : planes)
          EXPECT_EQ(view[plane].back() & ~tailMask(size), 0);
      }
    }
  }
}
