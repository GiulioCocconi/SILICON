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

#include "tests.hpp"

#include <algorithm>
#include <array>
#include <concepts>
#include <iterator>
#include <limits>
#include <random>
#include <ranges>
#include <span>
#include <sstream>
#include <utility>
#include <vector>

#include <utils/ranges_wrapper.hpp>

namespace SILICON::core {

struct BusValueStorageTestAccess {
  static std::span<const std::uint64_t> plane(const BusValue& value, std::size_t index)
  {
    return {value.storage.plane(static_cast<detail::Plane>(index)),
            value.storage.usedWords()};
  }
  static std::span<const std::uint64_t> usedPlane(const BusValue& value,
                                                  std::size_t     index)
  {
    return value.storage.usedPlane(static_cast<detail::Plane>(index));
  }
  static bool        dynamic(const BusValue& value) { return value.storage.isDynamic(); }
  static std::size_t capacityWords(const BusValue& value)
  {
    return value.storage.capacityWords();
  }
};

}  // namespace SILICON::core

namespace {

constexpr auto       L = State::LOW;
constexpr auto       H = State::HIGH;
constexpr auto       X = State::UNKNOWN;
constexpr auto       E = State::ERROR;
constexpr auto       Z = State::HIGH_IMPEDANCE;
constexpr std::array states{L, H, X, E, Z};

static_assert(sizeof(State) == 1);
static_assert(std::to_underlying(L) == 0b000);
static_assert(std::to_underlying(H) == 0b001);
static_assert(std::to_underlying(X) == 0b110);
static_assert(std::to_underlying(E) == 0b100);
static_assert(SILICON::wireUtils::isKnownBinary(L));
static_assert(SILICON::wireUtils::isKnownBinary(H));
static_assert(!SILICON::wireUtils::isKnownBinary(X));
static_assert(!SILICON::wireUtils::isKnownBinary(E));
static_assert(stateToChar(X) == 'X');
static_assert(stateFromChar('e') == E);

static_assert(std::random_access_iterator<BusValue::iterator>);
static_assert(std::random_access_iterator<BusValue::const_iterator>);
static_assert(std::ranges::random_access_range<BusValue>);
static_assert(std::ranges::random_access_range<const BusValue>);
static_assert(!std::ranges::contiguous_range<BusValue>);
static_assert(std::indirectly_writable<BusValue::iterator, State>);
static_assert(std::permutable<BusValue::iterator>);
static_assert(std::convertible_to<BusValue::iterator, BusValue::const_iterator>);
static_assert(!std::convertible_to<BusValue::const_iterator, BusValue::iterator>);
static_assert(std::same_as<decltype(BusValue{}[0]), State>);
static_assert(std::same_as<decltype(BusValue{}.at(0)), State>);
static_assert(std::same_as<decltype(BusValue{}.front()), State>);
static_assert(std::same_as<decltype(BusValue{}.back()), State>);

void expectValue(const BusValue& actual, const std::vector<State>& expected)
{
  ASSERT_EQ(actual.size(), expected.size());
  EXPECT_TRUE(std::ranges::equal(actual, expected));

  EXPECT_EQ(actual.isBinary(),
            std::ranges::all_of(expected, SILICON::wireUtils::isKnownBinary));
  EXPECT_EQ(actual.hasUnknowns(),
            std::ranges::contains(expected, X) || std::ranges::contains(expected, Z));
  EXPECT_EQ(actual.hasErrors(), std::ranges::contains(expected, E));

  // Construct each plane from logical states, independently of the storage code.
  const auto used = expected.size() / 64 + (expected.size() % 64 != 0);
  std::array<std::vector<std::uint64_t>, 3> planes;
  for (auto& plane : planes)
    plane.resize(used);
  for (std::size_t index = 0; index < expected.size(); ++index) {
    const std::array bits{
        expected[index] == X || expected[index] == E || expected[index] == Z,
        expected[index] == X, expected[index] == H || expected[index] == Z};
    for (std::size_t p = 0; p < planes.size(); ++p)
      if (bits[p])
        planes[p][index / 64] |= std::uint64_t{1} << (index % 64);
  }
  for (std::size_t p = 0; p < planes.size(); ++p)
    EXPECT_TRUE(
        std::ranges::equal(BusValueStorageTestAccess::plane(actual, p), planes[p]));
}

}  // namespace

TEST(StateEncodingTest, CharactersAreIndependentOfNumericEncoding)
{
  constexpr std::array characters{'0', '1', 'X', 'E', 'Z'};
  for (std::size_t i = 0; i < states.size(); ++i) {
    EXPECT_EQ(stateToChar(states[i]), characters[i]);
    EXPECT_EQ(stateFromChar(characters[i]), states[i]);
    EXPECT_EQ(SILICON::wireUtils::isKnownBinary(states[i]), i < 2);
  }
  EXPECT_EQ(stateFromChar('x'), X);
  EXPECT_EQ(stateFromChar('e'), E);
  for (const char invalid : {'?', '2', ' ', '\0'})
    EXPECT_THROW((void)stateFromChar(invalid), std::invalid_argument);
}

TEST(StateEncodingTest, PreservesEveryLogicTruthTableEntry)
{
  constexpr State      conjunction[5][5] = {{L, L, L, E, L},
                                            {L, H, X, E, X},
                                            {L, X, X, E, X},
                                            {E, E, E, E, E},
                                            {L, X, X, E, X}};
  constexpr State      disjunction[5][5] = {{L, H, X, E, X},
                                            {H, H, H, E, H},
                                            {X, H, X, E, X},
                                            {E, E, E, E, E},
                                            {X, H, X, E, X}};
  constexpr State      exclusiveOr[5][5] = {{L, H, X, E, X},
                                            {H, L, X, E, X},
                                            {X, X, X, E, X},
                                            {E, E, E, E, E},
                                            {X, X, X, E, X}};
  constexpr std::array inverse{H, L, X, E, X};

  for (std::size_t a = 0; a < states.size(); ++a) {
    EXPECT_EQ(!states[a], inverse[a]);
    for (std::size_t b = 0; b < states.size(); ++b) {
      EXPECT_EQ(states[a] && states[b], conjunction[a][b]);
      EXPECT_EQ(states[a] || states[b], disjunction[a][b]);
      EXPECT_EQ(states[a] ^ states[b], exclusiveOr[a][b]);
    }
  }
}

TEST(PackedBusValueTest, PacksExactEncodingAcrossWordBoundaries)
{
  for (const std::size_t width :
       {0, 1, 20, 21, 22, 42, 43, 63, 64, 65, 127, 128, 129, 130, 1024}) {
    SCOPED_TRACE(width);
    std::vector<State> expected;
    for (std::size_t index = 0; index < width; ++index)
      expected.push_back(states[index % states.size()]);
    BusValue actual(expected.begin(), expected.end());
    expectValue(actual, expected);

    // Every position is written with every state; neighboring values must survive.
    for (std::size_t index = 0; index < width; ++index) {
      for (const State state : states) {
        actual[index]   = state;
        expected[index] = state;
        ASSERT_TRUE(std::ranges::equal(actual, expected)) << index;
      }
    }
    expectValue(actual, expected);
  }
}

TEST(PackedBusValueTest, ProxyAssignmentCopiesStatesAndSupportsSwap)
{
  BusValue value{H, L, X, E};
  value[0] = value[2];
  value[2] = H;
  EXPECT_EQ(value, (BusValue{X, L, H, E}));

  const auto destination = value[1];
  destination            = value[3];
  EXPECT_EQ(value, (BusValue{X, E, H, E}));

  value[0] = value[0];
  std::ranges::iter_swap(value.begin(), value.begin() + 2);
  EXPECT_EQ(value, (BusValue{H, E, X, E}));
  auto proxy = value[0];
  proxy      = L;
  EXPECT_EQ(static_cast<State>(value.front()), L);
  EXPECT_EQ(std::ranges::iter_move(value.begin() + 2), X);

  BusValue other{H};
  using std::swap;
  swap(value[0], other[0]);
  EXPECT_EQ(static_cast<State>(value[0]), H);
  EXPECT_EQ(static_cast<State>(other[0]), L);
}

TEST(PackedBusValueTest, SupportsRangesAndConstIteratorInteroperability)
{
  BusValue value(130, L);
  for (auto&& [index, state] : value | SILICON::views::enumerate)
    state = states[static_cast<std::size_t>(index) % states.size()];

  const BusValue& immutable = value;
  EXPECT_EQ(value.begin(), immutable.begin());
  EXPECT_EQ(immutable.end() - value.begin(), 130);
  EXPECT_EQ(value.end() - immutable.begin(), 130);
  EXPECT_TRUE(value.begin() < immutable.end());
  EXPECT_EQ(value.begin()[21], static_cast<State>(value[21]));
  EXPECT_EQ(*(21 + value.begin()), static_cast<State>(value[21]));

  const auto reversed = value | std::views::reverse | std::ranges::to<BusValue>();
  EXPECT_TRUE(std::ranges::equal(reversed, immutable | std::views::reverse));
  std::ranges::reverse(value);
  EXPECT_EQ(value, reversed);

  std::ranges::fill(value, X);
  EXPECT_EQ(value, BusValue(130, X));
  std::ranges::transform(value, value.begin(), [](State state) { return !state; });
  EXPECT_EQ(value, BusValue(130, X));
  const std::array replacement{H, L, E, X};
  std::ranges::copy(replacement, value.begin() + 20);
  EXPECT_TRUE(std::ranges::equal(value | std::views::drop(20) | std::views::take(4),
                                 replacement));

  std::istringstream input("01XE");
  const auto         parsed = std::ranges::istream_view<char>(input)
                      | std::views::transform(stateFromChar)
                      | std::ranges::to<BusValue>();
  EXPECT_EQ(parsed, (BusValue{L, H, X, E}));
}

TEST(PackedBusValueTest, TemporaryElementAccessReturnsIndependentStates)
{
  const auto first   = busValueFromBits("XE").front();
  const auto last    = busValueFromBits("XE").back();
  const auto indexed = busValueFromBits("XE")[0];
  const auto checked = busValueFromBits("XE").at(1);
  EXPECT_EQ(first, E);
  EXPECT_EQ(last, X);
  EXPECT_EQ(indexed, E);
  EXPECT_EQ(checked, X);
}

TEST(PackedBusValueTest, ResizeClearsDiscardedBitsAndDefaultsToLow)
{
  for (std::size_t width = 0; width < 130; ++width) {
    BusValue value(150, E);
    value.resize(width);
    expectValue(value, std::vector<State>(width, E));
    value.resize(150);
    std::vector<State> expected(width, E);
    expected.resize(150, L);
    expectValue(value, expected);

    value.clear();
    EXPECT_TRUE(value.empty());
    value.resize(150, X);
    expectValue(value, std::vector<State>(150, X));
  }
}

TEST(PackedBusValueTest, ConstructionAssignmentAndMovesPreserveValues)
{
  BusValue value{L, H, X, E};
  BusValue copy = value;
  copy[0]       = E;
  EXPECT_NE(copy, value);
  copy = value;
  EXPECT_EQ(copy, value);

  BusValue moved(std::move(copy));
  EXPECT_EQ(moved, value);
  EXPECT_TRUE(copy.empty());
  copy.push_back(H);
  EXPECT_EQ(copy, BusValue{H});

  BusValue assigned(130, X);
  assigned = std::move(moved);
  EXPECT_EQ(assigned, value);
  EXPECT_TRUE(moved.empty());
  moved.resize(65, E);
  expectValue(moved, std::vector<State>(65, E));

  value.assign(value.begin() + 1, value.end());
  EXPECT_EQ(value, (BusValue{H, X, E}));
  value.assign({L, E});
  value = {X, H};
  value.assign(65, X);
  expectValue(value, std::vector<State>(65, X));
  value.pop_back();
  EXPECT_EQ(value.size(), 64);
  value.at(63) = H;
  EXPECT_EQ(std::as_const(value).at(63), H);
  EXPECT_THROW((void)value.at(64), std::out_of_range);
  EXPECT_THROW((void)std::as_const(value).at(64), std::out_of_range);
}

TEST(PackedBusValueTest, ComparisonUsesLogicalOrderAndLength)
{
  EXPECT_GT((BusValue{H}), (BusValue{L, H}));
  EXPECT_LT((BusValue{E}), (BusValue{X}));
  EXPECT_LT((BusValue{H}), (BusValue{H, L}));
  EXPECT_LT(BusValue{}, BusValue{L});
  EXPECT_NE(BusValue(21, L), BusValue(22, L));

  const std::vector<std::vector<State>> examples{
      {}, {L}, {H}, {E}, {X}, {L, H}, {H, L}, {H, H}, std::vector<State>(65, X)};
  for (const auto& a : examples) {
    for (const auto& b : examples) {
      const BusValue packedA(a.begin(), a.end());
      const BusValue packedB(b.begin(), b.end());
      EXPECT_EQ(packedA == packedB, a == b);
      EXPECT_EQ(packedA <=> packedB, a <=> b);
    }
  }
}

TEST(PackedBusValueTest, RejectsOverflowWithoutChangingValue)
{
  BusValue   value(22, X);
  const auto before = value;
  EXPECT_THROW(value.resize(BusValue::max_size() + 1), std::length_error);
  EXPECT_THROW(value.reserve(std::numeric_limits<std::size_t>::max()), std::length_error);
  EXPECT_EQ(value, before);
}

TEST(PackedBusValueTest, DeterministicMutationsMatchReferenceVector)
{
  std::mt19937       random(0x51C0);
  BusValue           actual;
  std::vector<State> expected;

  for (int step = 0; step < 10000; ++step) {
    SCOPED_TRACE(step);
    const auto  width = random() % 1025;
    const State fill  = states[random() % states.size()];
    switch (random() % 7) {
      case 0:
        actual.push_back(fill);
        expected.push_back(fill);
        break;
      case 1:
        actual.resize(width, fill);
        expected.resize(width, fill);
        break;
      case 2:
        actual.assign(width, fill);
        expected.assign(width, fill);
        break;
      case 3:
        if (!expected.empty()) {
          const auto index = random() % expected.size();
          actual[index]    = fill;
          expected[index]  = fill;
        }
        break;
      case 4:
        actual.reserve(width);
        expected.reserve(width);
        break;
      case 5: {
        BusValue copy(actual);
        actual = std::move(copy);
        break;
      }
      case 6:
        if (!expected.empty()) {
          const auto from = random() % expected.size();
          const auto to   = random() % expected.size();
          actual[to]      = actual[from];
          expected[to]    = expected[from];
        }
        break;
    }
    expectValue(actual, expected);
  }
}

TEST(PackedBusValueTest, WideMixedStateTextRoundTrips)
{
  BusValue value;
  for (std::size_t index = 0; index < 130; ++index)
    value.push_back(states[index % states.size()]);
  const auto text = formatValue(value, BusValueFormat::Raw);
  EXPECT_EQ(text.size(), value.size());
  EXPECT_EQ(busValueFromBits(text), value);
  EXPECT_EQ(valueFromStr(text).value, value);
  EXPECT_EQ(formatValue(value, BusValueFormat::Hex), text);
  EXPECT_EQ(formatInteger(5, BusValueFormat::Bin, 4), "0101");
  EXPECT_EQ(busValueFromBits("eX10"), (BusValue{L, H, X, E}));
}

TEST(PackedBusValueTest, BulkFillAndResizePreserveEveryStateAndPadding)
{
  constexpr std::array<std::size_t, 12> widths{0,  1,   8,   32,  63,  64,
                                               65, 127, 128, 129, 256, 1024};
  for (const auto width : widths) {
    for (const State initial : states) {
      BusValue           actual(width, initial);
      std::vector<State> expected(width, initial);
      expectValue(actual, expected);
      for (const auto nextWidth : widths) {
        for (const State fill : states) {
          auto resized   = actual;
          auto reference = expected;
          resized.resize(nextWidth, fill);
          reference.resize(nextWidth, fill);
          expectValue(resized, reference);
          resized.assign(nextWidth, fill);
          expectValue(resized, std::vector<State>(nextWidth, fill));
        }
      }
    }
  }
}

TEST(PackedBusValueTest, ClassificationHandlesLateStatesAndReservedEncoding)
{
  for (const std::size_t width : {1, 63, 64, 65, 128, 129, 1024}) {
    BusValue actual(width, H);
    for (const State state : states) {
      actual.back() = state;
      EXPECT_EQ(actual.isBinary(), state == H || state == L);
      EXPECT_EQ(actual.hasUnknowns(), state == X || state == Z);
      EXPECT_EQ(actual.hasErrors(), state == E);
    }
    actual.back() = Z;
    EXPECT_FALSE(actual.isBinary());
    EXPECT_TRUE(actual.hasUnknowns());
    EXPECT_TRUE(actual.hasHighImpedance());
    EXPECT_FALSE(actual.hasErrors());
  }
}

TEST(PackedBusValueTest, UsedPlaneTracksLogicalWordsNotReservedCapacity)
{
  BusValue value(65, H);
  value.reserve(4096);
  EXPECT_EQ(BusValueStorageTestAccess::usedPlane(value, 0).size(), 2);
  EXPECT_GT(BusValueStorageTestAccess::capacityWords(value), 2);
  value.resize(1, X);
  EXPECT_EQ(BusValueStorageTestAccess::usedPlane(value, 2).size(), 1);
  value.clear();
  EXPECT_TRUE(BusValueStorageTestAccess::usedPlane(value, 1).empty());
}

TEST(PackedBusValueTest, IsZeroRequiresEveryStateLow)
{
  EXPECT_TRUE(BusValue{}.isZero());
  for (const auto width : {std::size_t{1}, std::size_t{64}, std::size_t{65},
                           std::size_t{129}, std::size_t{1024}}) {
    BusValue value(width, L);
    EXPECT_TRUE(value.isZero());
    for (const auto raw : {0u, 1u, 2u, 4u, 5u, 6u, 7u}) {
      value.front() = L;
      value.back()  = L;
      value.resize(width, L);
      value[width / 2] = static_cast<State>(raw);
      EXPECT_EQ(value.isZero(), raw == 0) << "width=" << width << " raw=" << raw;
    }
  }
}

TEST(PackedBusValueTest, ComparisonIgnoresSpareCapacityAndDiscardedWords)
{
  BusValue wide(1024, X);
  wide.resize(65, H);
  BusValue narrow(65, X);
  narrow.reserve(4096);
  EXPECT_EQ(wide, narrow);
  narrow.back() = E;
  EXPECT_NE(wide, narrow);
  wide.clear();
  EXPECT_EQ(wide, BusValue{});
}

TEST(PackedBusValueTest, InlineAndDynamicTransitionsPreserveLogicalValues)
{
  if constexpr (sizeof(std::size_t) == 8) {
    EXPECT_EQ(sizeof(BusValue), 32);
  }
  constexpr std::array<std::size_t, 10> widths{0, 1, 8, 63, 64, 65, 127, 128, 129, 1024};
  for (const auto width : widths) {
    std::vector<State> reference;
    for (std::size_t bit = 0; bit < width; ++bit)
      reference.push_back(states[bit % states.size()]);
    BusValue value(reference.begin(), reference.end());
    EXPECT_EQ(BusValueStorageTestAccess::dynamic(value), width > 64);
    for (const auto nextWidth : widths) {
      auto resized  = value;
      auto expected = reference;
      resized.resize(nextWidth, E);
      expected.resize(nextWidth, E);
      expectValue(resized, expected);
      EXPECT_EQ(BusValueStorageTestAccess::dynamic(resized), nextWidth > 64);
      resized.resize(1024, X);
      expected.resize(1024, X);
      expectValue(resized, expected);
      resized.assign(nextWidth, H);
      expectValue(resized, std::vector<State>(nextWidth, H));
      EXPECT_EQ(BusValueStorageTestAccess::dynamic(resized), nextWidth > 64);
    }
  }
}

TEST(PackedBusValueTest, CopyMoveAndSwapAcrossStorageModes)
{
  constexpr std::array<std::size_t, 8> widths{0, 1, 63, 64, 65, 128, 129, 1024};
  for (const auto sourceWidth : widths) {
    for (const auto destinationWidth : widths) {
      BusValue source(sourceWidth, X);
      BusValue destination(destinationWidth, E);
      destination = source;
      EXPECT_EQ(BusValueStorageTestAccess::dynamic(destination), sourceWidth > 64);
      expectValue(destination, std::vector<State>(sourceWidth, X));
      destination = std::move(source);
      EXPECT_TRUE(source.empty());
      EXPECT_FALSE(BusValueStorageTestAccess::dynamic(source));
      expectValue(destination, std::vector<State>(sourceWidth, X));
      source.resize(destinationWidth, H);
      swap(source, destination);
      expectValue(source, std::vector<State>(sourceWidth, X));
      expectValue(destination, std::vector<State>(destinationWidth, H));
      auto* alias = &source;
      source      = *alias;
      source      = std::move(*alias);
      source.swap(*alias);
      expectValue(source, std::vector<State>(sourceWidth, X));
    }
  }
}

TEST(PackedBusValueTest, ReservationAndCopyAssignmentReuseDynamicStorage)
{
  BusValue value(8, E);
  value.reserve(4096);
  EXPECT_EQ(value.size(), 8);
  EXPECT_TRUE(BusValueStorageTestAccess::dynamic(value));
  const auto* allocation = BusValueStorageTestAccess::plane(value, 0).data();
  const auto  capacity   = BusValueStorageTestAccess::capacityWords(value);
  value.resize(1024, H);
  std::vector<State> expected(8, E);
  expected.resize(1024, H);
  expectValue(value, expected);
  EXPECT_EQ(BusValueStorageTestAccess::plane(value, 0).data(), allocation);
  value = BusValue(129, X);
  // Move assignment may replace storage; copy assignment below must reuse it.
  value.reserve(4096);
  allocation = BusValueStorageTestAccess::plane(value, 0).data();
  const BusValue other(257, H);
  value = other;
  EXPECT_EQ(BusValueStorageTestAccess::plane(value, 0).data(), allocation);
  EXPECT_EQ(BusValueStorageTestAccess::capacityWords(value), capacity);
  EXPECT_EQ(value, other);
  value.resize(64);
  EXPECT_FALSE(BusValueStorageTestAccess::dynamic(value));
  expectValue(value, std::vector<State>(64, H));
  value.reserve(1024);
  value.clear();
  EXPECT_FALSE(BusValueStorageTestAccess::dynamic(value));
  EXPECT_EQ(value, BusValue{});
}

namespace {

struct LogicalPrimitive {
  State (*scalar)(const State&, const State&);
  BusValue& (*packed)(BusValue&, const BusValue&);
};
constexpr std::array logicalPrimitives{
    LogicalPrimitive{&operator&&,
                     [](BusValue& a, const BusValue& b) -> BusValue& { return a &= b; }},
    LogicalPrimitive{&operator||,
                     [](BusValue& a, const BusValue& b) -> BusValue& { return a |= b; }},
    LogicalPrimitive{&operator^,
                     [](BusValue& a, const BusValue& b) -> BusValue& { return a ^= b; }}};

void expectLogicalPrimitives(const BusValue& lhs, const BusValue& rhs)
{
  const auto lhsBefore = lhs;
  const auto rhsBefore = rhs;
  for (const auto& operation : logicalPrimitives) {
    std::vector<State> expected(lhs.size());
    for (std::size_t bit = 0; bit < lhs.size(); ++bit)
      expected[bit] = operation.scalar(lhs[bit], rhs[bit]);
    auto actual = lhs;
    // Exercise different plane strides and unused (potentially dirty) capacity.
    actual.reserve(lhs.size() + 257);
    EXPECT_EQ(&operation.packed(actual, rhs), &actual);
    expectValue(actual, expected);

    auto self = lhs;
    for (std::size_t bit = 0; bit < lhs.size(); ++bit)
      expected[bit] = operation.scalar(lhs[bit], lhs[bit]);
    operation.packed(self, self);
    expectValue(self, expected);
  }
  for (const State mask : states) {
    std::vector<State> expected(lhs.size());
    for (std::size_t bit = 0; bit < lhs.size(); ++bit)
      expected[bit] = lhs[bit] && mask;
    auto actual = lhs;
    actual.reserve(lhs.size() + 257);
    EXPECT_EQ(&(actual &= mask), &actual);
    expectValue(actual, expected);
    expectValue(lhs & mask, expected);
  }
  std::vector<State> inverted(lhs.size());
  std::ranges::transform(lhs, inverted.begin(), [](State state) { return !state; });
  auto actual = lhs;
  actual.reserve(lhs.size() + 257);
  EXPECT_EQ(&actual.invert(), &actual);
  expectValue(actual, inverted);
  expectValue(!lhs, inverted);
  auto normalized = lhs;
  for (auto&& state : normalized)
    if (state == Z)
      state = X;
  EXPECT_EQ(!actual, normalized);

  auto conjunction = lhs;
  auto disjunction = lhs;
  auto exclusiveOr = lhs;
  conjunction &= rhs;
  disjunction |= rhs;
  exclusiveOr ^= rhs;
  EXPECT_EQ(lhs & rhs, conjunction);
  EXPECT_EQ(lhs | rhs, disjunction);
  EXPECT_EQ(lhs ^ rhs, exclusiveOr);
  EXPECT_EQ(lhs, lhsBefore);
  EXPECT_EQ(rhs, rhsBefore);
}

}  // namespace

TEST(PackedBusValueLogicTest, ExhaustiveTruthTablesAtStorageBoundaries)
{
  for (const std::size_t width : {0, 1, 7, 32, 63, 64, 65, 127, 128, 129, 1024, 4097}) {
    SCOPED_TRACE(width);
    for (const State lhs : states)
      for (const State rhs : states)
        expectLogicalPrimitives(BusValue(width, lhs), BusValue(width, rhs));
  }
}

TEST(PackedBusValueLogicTest, RandomMixedPlanesMatchScalarLogicAndCanonicalPadding)
{
  std::mt19937 random(0xB175);
  // Every tail length, multiple complete words, and both storage modes.
  for (std::size_t width = 0; width < 260; ++width) {
    SCOPED_TRACE(width);
    BusValue lhs(width), rhs(width);
    lhs.reserve(1024);
    rhs.reserve(2048);
    for (std::size_t bit = 0; bit < width; ++bit) {
      lhs[bit] = states[random() % states.size()];
      rhs[bit] = states[random() % states.size()];
    }
    expectLogicalPrimitives(lhs, rhs);
  }
  for (int trial = 0; trial < 30; ++trial) {
    const auto width = 260 + random() % 10000;
    BusValue   lhs(width, E), rhs(width, X);
    // Shrinking leaves discarded words outside the logical value.
    lhs.resize(width - 129);
    rhs.resize(width - 129);
    for (std::size_t bit = 0; bit < lhs.size(); ++bit) {
      lhs[bit] = states[random() % states.size()];
      rhs[bit] = states[random() % states.size()];
    }
    expectLogicalPrimitives(lhs, rhs);
  }
}

TEST(PackedBusValueLogicTest, MismatchedWidthsThrowWithoutChangingOperands)
{
  for (const std::size_t width : {0, 1, 64, 65, 129}) {
    for (const auto& operation : logicalPrimitives) {
      BusValue       lhs(width, X);
      const BusValue rhs(width + 1, E);
      EXPECT_THROW(operation.packed(lhs, rhs), std::invalid_argument);
      EXPECT_EQ(lhs, BusValue(width, X));
      EXPECT_EQ(rhs, BusValue(width + 1, E));
    }
  }
  EXPECT_THROW((void)(BusValue(1) & BusValue(2)), std::invalid_argument);
  EXPECT_THROW((void)(BusValue(2) | BusValue(1)), std::invalid_argument);
  EXPECT_THROW((void)(BusValue{} ^ BusValue(1)), std::invalid_argument);
}
