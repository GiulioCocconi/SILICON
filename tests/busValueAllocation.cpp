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

#include <core/busValueArithmetic.hpp>
#include <core/memoryStorage.hpp>
#include <gtest/gtest.h>

#include <array>
#include <cstdlib>
#include <new>
#include <ranges>
#include <stdexcept>

namespace {

struct ArrayAllocationState {
  bool        tracking    = false;
  bool        fail        = false;
  std::size_t allocations = 0;
  std::size_t releases    = 0;
};
thread_local ArrayAllocationState arrayState;

// BusValue uses array new for its single heap block. Track only a scoped
// operation, leaving GoogleTest's own allocations outside the measurement.
class ArrayAllocations {
  ArrayAllocationState previous = arrayState;

public:
  explicit ArrayAllocations(bool fail = false) { arrayState = {true, fail, 0, 0}; }
  ~ArrayAllocations() { arrayState = previous; }
  ArrayAllocations(const ArrayAllocations&)            = delete;
  ArrayAllocations& operator=(const ArrayAllocations&) = delete;
  std::size_t       count() const { return arrayState.allocations; }
  std::size_t       releases() const { return arrayState.releases; }
};

}  // namespace

void* operator new[](std::size_t size)
{
  if (arrayState.tracking) {
    ++arrayState.allocations;
    if (arrayState.fail)
      throw std::bad_alloc();
  }
  if (auto* allocation = std::malloc(size == 0 ? 1 : size))
    return allocation;
  throw std::bad_alloc();
}

void operator delete[](void* allocation) noexcept
{
  if (allocation && arrayState.tracking)
    ++arrayState.releases;
  std::free(allocation);
}

void operator delete[](void* allocation, std::size_t) noexcept
{
  ::operator delete[](allocation);
}

using namespace SILICON::core;

TEST(BusValueAllocationTest, InlineConstructionCopyAndMoveNeverAllocate)
{
  const std::array<State, 64> states{};
  std::size_t                 allocations;
  {
    ArrayAllocations tracked;
    BusValue         empty;
    BusValue         filled(64, State::HIGH_IMPEDANCE);
    BusValue         range(states.begin(), states.end());
    BusValue         list{State::HIGH, State::UNKNOWN};
    BusValue         copy(filled);
    BusValue         moved(std::move(copy));
    empty = filled;
    list  = std::move(moved);
    std::swap(range, list);
    allocations = tracked.count();
  }
  EXPECT_EQ(allocations, 0);
}

TEST(BusValueAllocationTest, WideConstructionAndCopyUseOneAllocationEach)
{
  for (const std::size_t width : {65, 128, 129, 256, 1024}) {
    std::size_t constructed, copied, moved;
    {
      ArrayAllocations tracked;
      BusValue         value(width, State::UNKNOWN);
      constructed = tracked.count();
      BusValue copy(value);
      copied = tracked.count();
      BusValue target(std::move(copy));
      BusValue other;
      other = std::move(target);
      std::swap(other, value);
      moved = tracked.count();
    }
    EXPECT_EQ(constructed, 1);
    EXPECT_EQ(copied, 2);
    EXPECT_EQ(moved, 2);
  }
}

TEST(BusValueAllocationTest, ReservedCapacityAndCopyAssignmentAvoidAllocation)
{
  BusValue value;
  value.reserve(1024);
  const BusValue source(129, State::UNKNOWN);
  std::size_t    allocations;
  {
    ArrayAllocations tracked;
    value.resize(65, State::HIGH_IMPEDANCE);
    value.resize(256, State::HIGH);
    value.assign(1024, State::LOW);
    value = source;
    value.resize(128);
    value.resize(1024, State::HIGH);
    allocations = tracked.count();
  }
  EXPECT_EQ(allocations, 0);
}

TEST(BusValueAllocationTest, ShrinkingAndSmallAssignmentsBalanceHeapAllocations)
{
  for (const std::size_t width : {0, 1, 63, 64}) {
    std::size_t allocations, releases;
    {
      ArrayAllocations tracked;
      {
        BusValue value(1024, State::HIGH_IMPEDANCE);
        value.resize(width);
        EXPECT_EQ(value, BusValue(width, State::HIGH_IMPEDANCE));
        value.reserve(1024);
        value.assign(width, State::HIGH);
        EXPECT_EQ(value, BusValue(width, State::HIGH));
        const BusValue small(width, State::UNKNOWN);
        value.reserve(1024);
        value = small;
        EXPECT_EQ(value, small);
      }
      // Optimizers may remove a reserve/free pair entirely. Balance the calls
      // that actually occurred rather than requiring an observable free count.
      allocations = tracked.count();
      releases    = tracked.releases();
    }
    EXPECT_EQ(allocations, releases);
  }
}

TEST(BusValueAllocationTest, AllocationFailuresPreserveDestinationAndSource)
{
  const BusValue source(1024, State::UNKNOWN);
  for (const std::size_t width : {1, 64, 65, 128}) {
    BusValue   value(width, State::HIGH_IMPEDANCE);
    const auto before = value;
    {
      ArrayAllocations fail(true);
      EXPECT_THROW(value.reserve(4096), std::bad_alloc);
      EXPECT_THROW(value.resize(4096, State::HIGH), std::bad_alloc);
      EXPECT_THROW(value.assign(4096, State::LOW), std::bad_alloc);
      EXPECT_THROW(value = source, std::bad_alloc);
      EXPECT_THROW((void)BusValue(source), std::bad_alloc);
    }
    EXPECT_EQ(value, before);
    EXPECT_EQ(source, BusValue(1024, State::UNKNOWN));
  }
}

TEST(BusValueAllocationTest, ThrowingInputRangesReleasePartialStorage)
{
  auto throwing = std::views::iota(0, 130) | std::views::transform([](int index) {
                    if (index == 80)
                      throw std::runtime_error("test input failure");
                    return State::HIGH;
                  });
  auto unsized  = throwing | std::views::filter([](State) { return true; });
  for (bool sized : {false, true}) {
    BusValue    value(129, State::HIGH_IMPEDANCE);
    const auto  before = value;
    std::size_t allocations, releases;
    {
      ArrayAllocations tracked;
      if (sized)
        EXPECT_THROW(value = BusValue(throwing.begin(), throwing.end()),
                     std::runtime_error);
      else
        EXPECT_THROW(value = BusValue(unsized.begin(), unsized.end()),
                     std::runtime_error);
      allocations = tracked.count();
      releases    = tracked.releases();
    }
    EXPECT_GT(allocations, 0);
    EXPECT_EQ(allocations, releases);
    EXPECT_EQ(value, before);
  }
}

TEST(BusValueAllocationTest, InPlaceLogicNeverAllocatesOrReleasesStorage)
{
  for (const std::size_t width : {0, 1, 63, 64, 65, 129, 1024}) {
    BusValue       lhs(width, State::UNKNOWN);
    const BusValue rhs(width, State::HIGH);
    // Also cover inline-sized values held in reserved dynamic storage.
    for (const bool reserve : {false, true}) {
      if (reserve)
        lhs.reserve(4096);
      std::size_t allocations, releases;
      {
        ArrayAllocations tracked(true);
        lhs &= rhs;
        lhs |= rhs;
        lhs ^= rhs;
        lhs.invert();
        lhs &= State::HIGH;
        lhs &= State::UNKNOWN;
        lhs &= State::LOW;
        lhs &= lhs;
        lhs |= lhs;
        lhs ^= lhs;
        lhs &= State::HIGH_IMPEDANCE;
        allocations = tracked.count();
        releases    = tracked.releases();
      }
      EXPECT_EQ(allocations, 0);
      EXPECT_EQ(releases, 0);
      EXPECT_EQ(lhs, BusValue(width, State::LOW));
    }
  }
}

TEST(BusValueAllocationTest, LogicalValuesAllocateOnlyForResultAndReuseRvalues)
{
  for (const std::size_t width : {0, 1, 64, 65, 129, 1024}) {
    const BusValue lhs(width, State::UNKNOWN), rhs(width, State::HIGH);
    for (int operation = 0; operation < 5; ++operation) {
      BusValue    result;
      std::size_t allocations;
      {
        ArrayAllocations tracked;
        switch (operation) {
          case 0: result = lhs & rhs; break;
          case 1: result = lhs | rhs; break;
          case 2: result = lhs ^ rhs; break;
          case 3: result = !lhs; break;
          case 4: result = lhs & State::UNKNOWN; break;
        }
        allocations = tracked.count();
      }
      EXPECT_EQ(allocations, width > 64 ? 1 : 0);
      const auto expected = result;
      result              = lhs;
      {
        ArrayAllocations tracked(true);
        switch (operation) {
          case 0: result = std::move(result) & rhs; break;
          case 1: result = std::move(result) | rhs; break;
          case 2: result = std::move(result) ^ rhs; break;
          case 3: result = !std::move(result); break;
          case 4: result = std::move(result) & State::UNKNOWN; break;
        }
        allocations = tracked.count();
      }
      EXPECT_EQ(allocations, 0);
      EXPECT_EQ(result, expected);
    }
  }
}

TEST(BusValueAllocationTest, ArithmeticAllocatesOnlyItsResultAndComparisonNeverAllocates)
{
  for (const std::size_t width : {0, 1, 63, 64, 65, 129, 1024}) {
    for (const State fill : {State::HIGH, State::UNKNOWN, State::HIGH_IMPEDANCE}) {
      const BusValue a(width, fill), b(width, State::HIGH);
      BusValue       result;
      std::size_t    allocated;
      {
        ArrayAllocations tracked;
        result    = a + b;
        allocated = tracked.count();
      }
      EXPECT_EQ(allocated, width + 1 > 64 ? 1 : 0);
      {
        ArrayAllocations tracked;
        result    = twosComplement(a);
        allocated = tracked.count();
      }
      EXPECT_EQ(allocated, width > 64 ? 1 : 0);
      {
        ArrayAllocations tracked;
        result    = shift(a, 13, Signedness::SIGNED);
        allocated = tracked.count();
      }
      EXPECT_EQ(allocated, width > 64 ? 1 : 0);
      {
        ArrayAllocations tracked(true);
        (void)compare(a, b, Signedness::UNSIGNED);
        (void)compare(a, b, Signedness::SIGNED);
        allocated = tracked.count();
      }
      EXPECT_EQ(allocated, 0);
      if (fill == State::HIGH && width != 0) {
        {
          ArrayAllocations tracked;
          result    = multiply(a, b);
          allocated = tracked.count();
        }
        EXPECT_EQ(allocated, width * 2 > 64 ? 1 : 0);
      }
    }
  }
}

TEST(MemoryStorageAllocationTest, OneBackingAllocationRegardlessOfDepthOrWidth)
{
  for (std::size_t width : {1, 8, 64, 65, 129}) {
    for (std::size_t depth : {1, 3, 1024}) {
      std::size_t count;
      {
        ArrayAllocations tracked;
        MemoryStorage    storage(width, depth);
        count = tracked.count();
      }
      EXPECT_EQ(count, width * depth > 64 ? 1 : 0);
    }
  }
}

TEST(MemoryStorageAllocationTest, WritesNeverAllocateAndReadsOnlyAllocateTheirResult)
{
  for (std::size_t width : {1, 8, 63, 64, 65, 129, 1024}) {
    MemoryStorage  storage(width, 67);
    const BusValue value(width, State::HIGH_IMPEDANCE);
    std::size_t    allocations;
    {
      ArrayAllocations tracked(true);
      for (std::size_t address = 0; address < storage.size(); ++address)
        storage.write(address, value);
      allocations = tracked.count();
    }
    EXPECT_EQ(allocations, 0);
    for (const std::size_t address : {0, 1, 66}) {
      BusValue result;
      {
        ArrayAllocations tracked;
        result      = storage.read(address);
        allocations = tracked.count();
      }
      // A fresh wide result needs at most one block; optimized builds may
      // elide that allocation entirely when the result does not escape.
      EXPECT_LE(allocations, width > 64 ? 1 : 0);
      EXPECT_EQ(result, value);
    }
  }
}
