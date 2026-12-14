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

#include <core/memoryStorage.hpp>
#include <gtest/gtest.h>

#include <array>
#include <limits>
#include <random>
#include <vector>

using namespace SILICON::core;

namespace {
constexpr std::array states{State::LOW, State::HIGH, State::UNKNOWN, State::ERROR,
                            State::HIGH_IMPEDANCE};

BusValue randomValue(std::size_t width, std::mt19937_64& random)
{
  BusValue result(width);
  for (auto bit : result)
    bit = states[random() % states.size()];
  return result;
}
}  // namespace

TEST(MemoryStorageTest, InitializationMatchesPerCellStorage)
{
  for (std::size_t width : {1, 3, 8, 63, 64, 65, 127, 128, 129, 1024, 65535}) {
    for (std::size_t depth : {1, 3, 67}) {
      for (auto state : states) {
        MemoryStorage         packed(width, depth, state);
        std::vector<BusValue> reference(depth, BusValue(width, state));
        EXPECT_EQ(packed.size(), depth);
        EXPECT_EQ(packed.wordWidth(), width);
        EXPECT_FALSE(packed.empty());
        for (std::size_t address = 0; address < depth; ++address)
          ASSERT_EQ(packed.read(address), reference[address])
              << "width=" << width << " depth=" << depth << " address=" << address;
      }
    }
  }
}

TEST(MemoryStorageTest, RandomWritesMatchPerCellStorageAcrossAllAlignments)
{
  std::mt19937_64 random(0x5A017);
  // Odd widths and depth > 64 visit every start alignment. Sweep every tail
  // length on both sides of 64 and 128, plus much wider multiword cells.
  for (std::size_t width = 1; width <= 193; ++width) {
    constexpr std::size_t depth = 67;
    MemoryStorage         packed(width, depth);
    std::vector<BusValue> reference(depth, BusValue(width, State::UNKNOWN));
    for (std::size_t address = 0; address < depth; ++address) {
      auto value = randomValue(width, random);
      if (address % 2 == 0)
        value.reserve(4096);  // Source plane stride need not equal its used size.
      packed.write(address, value);
      reference[address] = value;
    }
    for (std::size_t iteration = 0; iteration < 150; ++iteration) {
      const auto address = random() % depth;
      const auto value   = randomValue(width, random);
      packed.write(address, value);
      reference[address] = value;
      // A subword replacement must preserve both adjacent cells.
      for (const auto candidate :
           {address, (address + 1) % depth, (address + depth - 1) % depth})
        ASSERT_EQ(packed.read(candidate), reference[candidate])
            << "width=" << width << " address=" << candidate;
    }
    for (std::size_t address = 0; address < depth; ++address)
      ASSERT_EQ(packed.read(address), reference[address]);
  }
  for (std::size_t width : {257, 1023, 1024, 4097, 65535}) {
    MemoryStorage         packed(width, 7);
    std::vector<BusValue> reference(7, BusValue(width, State::UNKNOWN));
    for (int iteration = 0; iteration < 40; ++iteration) {
      const auto address = random() % reference.size();
      reference[address] = randomValue(width, random);
      packed.write(address, reference[address]);
      for (std::size_t cell = 0; cell < reference.size(); ++cell)
        ASSERT_EQ(packed.read(cell), reference[cell]);
    }
  }
}

TEST(MemoryStorageTest, AllThreeEncodingBitsRoundTrip)
{
  // Storage preserves all eight encodings, including the three reserved patterns.
  for (std::size_t width : {1, 7, 63, 64, 65, 129}) {
    MemoryStorage packed(width, 67);
    for (unsigned encoding = 0; encoding < 8; ++encoding) {
      const auto          state = static_cast<State>(encoding);
      const MemoryStorage filled(width, 67, state);
      BusValue            value(width, state);
      for (std::size_t address = 0; address < packed.size(); ++address) {
        packed.write(address, value);
        EXPECT_EQ(packed.read(address), value);
        EXPECT_EQ(filled.read(address), value);
      }
    }
  }
}

TEST(MemoryStorageTest, RejectsInvalidGeometryAddressesAndWidths)
{
  MemoryStorage empty;
  EXPECT_TRUE(empty.empty());
  EXPECT_EQ(empty.size(), 0);
  EXPECT_EQ(empty.wordWidth(), 0);
  EXPECT_THROW((void)empty.read(0), std::out_of_range);
  EXPECT_THROW(empty.write(0, BusValue{}), std::out_of_range);
  EXPECT_THROW(MemoryStorage(0, 3), std::invalid_argument);
  EXPECT_THROW(MemoryStorage(3, 0), std::invalid_argument);
  EXPECT_THROW(MemoryStorage(2, std::numeric_limits<std::size_t>::max()),
               std::length_error);
  EXPECT_THROW(MemoryStorage(std::numeric_limits<std::size_t>::max(), 2),
               std::length_error);
  EXPECT_THROW(MemoryStorage(BusValue::max_size(), 2), std::length_error);
  MemoryStorage packed(65, 3, State::HIGH);
  EXPECT_THROW((void)packed.read(3), std::out_of_range);
  EXPECT_THROW((void)packed.read(std::numeric_limits<std::size_t>::max()),
               std::out_of_range);
  EXPECT_THROW(packed.write(3, BusValue(65)), std::out_of_range);
  EXPECT_THROW(packed.write(0, BusValue(64)), std::invalid_argument);
  EXPECT_THROW(packed.write(1, BusValue(66)), std::invalid_argument);
  for (std::size_t address = 0; address < packed.size(); ++address)
    EXPECT_EQ(packed.read(address), BusValue(65, State::HIGH));
}

TEST(MemoryStorageTest, CopiesOwnStorageAndMovesLeaveEmptyGeometry)
{
  MemoryStorage original(65, 3, State::ERROR);
  auto          copy = original;
  copy.write(1, BusValue(65, State::HIGH));
  EXPECT_EQ(original.read(1), BusValue(65, State::ERROR));
  MemoryStorage assigned;
  assigned = copy;
  copy.write(1, BusValue(65, State::LOW));
  EXPECT_EQ(assigned.read(1), BusValue(65, State::HIGH));
  MemoryStorage moved(std::move(assigned));
  EXPECT_TRUE(assigned.empty());
  EXPECT_EQ(assigned.wordWidth(), 0);
  EXPECT_EQ(moved.read(1), BusValue(65, State::HIGH));
  assigned = std::move(moved);
  EXPECT_TRUE(moved.empty());
  EXPECT_EQ(moved.wordWidth(), 0);
  EXPECT_EQ(assigned.read(1), BusValue(65, State::HIGH));
  assigned = MemoryStorage();
  EXPECT_TRUE(assigned.empty());
}

TEST(BusValueRangeTest, PackedTransfersMatchScalarCopiesAtEveryOffset)
{
  std::mt19937_64 random(0xB175);
  auto            source = randomValue(321, random);
  source.reserve(2048);
  for (std::size_t start = 0; start < 64; ++start) {
    for (std::size_t length : {0, 1, 63, 64, 65, 127, 128, 129, 257}) {
      BusValue   expected(source.begin() + start, source.begin() + start + length);
      const auto slice = source.slice(start, length);
      ASSERT_EQ(slice, expected);
      for (std::size_t to = 0; to < 64; ++to) {
        auto destination = randomValue(321, random);
        auto scalar      = destination;
        destination.reserve(4096);
        for (std::size_t bit = 0; bit < length; ++bit)
          scalar[to + bit] = expected[bit];
        destination.replace(to, slice);
        ASSERT_EQ(destination, scalar)
            << "start=" << start << " length=" << length << " to=" << to;
      }
    }
  }
}

TEST(BusValueRangeTest, BoundariesSelfReplacementAndIndependentResults)
{
  BusValue   value(129, State::ERROR);
  const auto original = value;
  value.replace(0, value);
  EXPECT_EQ(value, original);
  EXPECT_THROW(value.replace(1, value), std::out_of_range);
  EXPECT_EQ(value.slice(value.size(), 0), BusValue{});
  value.replace(value.size(), BusValue{});
  EXPECT_THROW((void)value.slice(130, 0), std::out_of_range);
  EXPECT_THROW((void)value.slice(129, 1), std::out_of_range);
  EXPECT_THROW((void)value.slice(1, std::numeric_limits<std::size_t>::max()),
               std::out_of_range);
  EXPECT_THROW(value.replace(std::numeric_limits<std::size_t>::max(), BusValue{}),
               std::out_of_range);
  EXPECT_EQ(value, original);
  auto slice = value.slice(1, 128);
  slice[0]   = State::HIGH;
  EXPECT_EQ(value, original);
  BusValue empty;
  EXPECT_EQ(empty.slice(0, 0), empty);
  empty.replace(0, empty);
}
