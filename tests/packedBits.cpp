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

#include <concepts>
#include <core/logicWord.hpp>
#include <core/packedBits.hpp>
#include <gtest/gtest.h>
#include <random>

using namespace SILICON::core;
using namespace SILICON::core::detail;

TEST(PackedBitsTest, RangeCopyPreservesSurroundingBitsAtEveryAlignment)
{
  std::mt19937_64     random(230);
  std::array<Word, 6> source;
  for (auto& word : source)
    word = random();
  for (std::size_t from = 0; from < wordBits; ++from)
    for (std::size_t to = 0; to < wordBits; ++to)
      for (std::size_t length : {0, 1, 63, 64, 65, 129}) {
        std::array<Word, 6> target;
        for (auto& word : target)
          word = random();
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
    EXPECT_EQ(word.unknowns(),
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
  const ConstLogicPlanes constPlanes{nonBinary, special, value};
  static_assert(std::same_as<decltype(constPlanes.nonBinary), std::span<const Word>>);
  static_assert(std::same_as<decltype(planes.nonBinary), std::span<Word>>);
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

TEST(PackedBitsTest, ShiftPlanesMatchesPerBitReference)
{
  for (const auto sourceState : {State::LOW, State::HIGH, State::UNKNOWN, State::ERROR}) {
    for (const auto size :
         {std::size_t{1}, std::size_t{2}, std::size_t{63}, std::size_t{64},
          std::size_t{65}, std::size_t{127}, std::size_t{128}}) {
      std::array<std::array<Word, 2>, 3> source{};
      for (std::size_t bit = 0; bit < size; ++bit) {
        const auto state =
            static_cast<State>((std::to_underlying(sourceState) + bit) % 8);
        for (const auto plane : planes)
          source[std::to_underlying(plane)][bit / wordBits] |=
              stateFill(state, plane) & (Word{1} << (bit % wordBits));
      }
      const auto  words = wordsForBits(size);
      LogicPlanes sourcePlanes{std::span{source[0]}.first(words),
                               std::span{source[1]}.first(words),
                               std::span{source[2]}.first(words)};
      for (const auto filler : {State::LOW, State::HIGH, State::UNKNOWN, State::ERROR}) {
        for (auto amount = -static_cast<std::ptrdiff_t>(size) + 1;
             amount < static_cast<std::ptrdiff_t>(size); ++amount) {
          std::array<std::array<Word, 2>, 3> target{};
          LogicPlanes targetPlanes{std::span{target[0]}.first(words),
                                   std::span{target[1]}.first(words),
                                   std::span{target[2]}.first(words)};
          shiftPlanes(sourcePlanes, targetPlanes, amount, filler, size);
          for (std::size_t bit = 0; bit < size; ++bit) {
            const auto sourceBit = static_cast<std::ptrdiff_t>(bit) + amount;
            auto       expected  = amount > 0 ? filler : State::LOW;
            if (sourceBit >= 0 && sourceBit < static_cast<std::ptrdiff_t>(size)) {
              const auto index = static_cast<std::size_t>(sourceBit);
              expected =
                  decodeState(source[0][index / wordBits], source[1][index / wordBits],
                              source[2][index / wordBits], index % wordBits);
            }
            const auto mask = Word{1} << (bit % wordBits);
            for (const auto plane : planes)
              ASSERT_EQ(target[std::to_underlying(plane)][bit / wordBits] & mask,
                        stateFill(expected, plane) & mask)
                  << "amount=" << amount << " bit=" << bit
                  << " plane=" << std::to_underlying(plane);
          }
        }
      }
    }
  }
}
