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

#include <algorithm>
#include <span>
#include <utility>

#include <core/busValueNumeric.hpp>

namespace SILICON::core {
namespace {

  using detail::allBits;
  using detail::BusValueAccess;
  using detail::LogicWord;
  using detail::Word;
  using detail::wordBits;

  enum class Bound { lower, upper };

  // Synthesizes numeric endpoints word by word without allocating a bus.
  struct NumericalBound {
    std::span<const Word> values;
    std::span<const Word> nonBinary;
    std::size_t           size;
    Signedness            signedness;
    Bound                 bound;
    bool                  negative;

    [[nodiscard]] Word word(const std::size_t index) const noexcept
    {
      const auto extension = negative ? allBits : Word{0};
      if (index >= values.size()) {
        return extension;
      }

      const auto unknown = nonBinary[index];
      // Start with known bits, zeroing out all positions with unknown values.
      auto bits = values[index] & ~unknown;

      // To maximize the value (Upper Bound), assume all unknown bits resolve to logic 1.
      // To minimize the value (Lower Bound), unknown bits remain logic 0.
      if (bound == Bound::upper) {
        bits |= unknown;
      }

      // Handle the most-significant word containing the logical sign bit.
      if (index == values.size() - 1) {
        const auto signMask = Word{1} << ((size - 1) % wordBits);

        // An unknown sign bit has negative weight, reversing its endpoint choice.
        if (signedness == Signedness::SIGNED && (unknown & signMask) != 0) {
          bits = (bound == Bound::upper) ? (bits & ~signMask) : (bits | signMask);
        }

        // Apply sign/zero extension to fill the unused storage padding.
        bits |= (extension & ~detail::tailMask(size));
      }
      return bits;
    }
  };

  // Compares two bounds lexicographically from most-significant word to least-significant
  // word.
  [[nodiscard]] std::strong_ordering compareBounds(const NumericalBound& left,
                                                   const NumericalBound& right,
                                                   const std::size_t     words) noexcept
  {
    if (left.negative != right.negative) {
      return left.negative ? std::strong_ordering::less : std::strong_ordering::greater;
    }

    for (std::size_t word = words; word-- > 0;) {
      const auto a = left.word(word);
      const auto b = right.word(word);
      if (a != b) {
        return a <=> b;
      }
    }
    return std::strong_ordering::equal;
  }

  struct WordSum {
    LogicWord value;
    State     carry;
  };

  // The zero right operand in two's complement reduces the full adder to
  // sum = left ^ carry, carry = left && carry.
  [[nodiscard]] WordSum addScalarWord(LogicWord left, const LogicWord right, State carry,
                                      const std::size_t bits, const bool negate) noexcept
  {
    if (negate)
      left = left.inverted();
    LogicWord result{};
    for (std::size_t bit = 0; bit < bits; ++bit) {
      if (carry == State::ERROR) {
        result.nonBinary |= allBits << bit;
        break;
      }
      const auto a         = left.stateAt(bit);
      const auto b         = right.stateAt(bit);
      const auto propagate = negate ? a : a ^ b;
      const auto sum       = propagate ^ carry;
      const auto mask      = Word{1} << bit;
      result.nonBinary |= detail::stateFill(sum, detail::Plane::nonBinary) & mask;
      result.special |= detail::stateFill(sum, detail::Plane::special) & mask;
      result.value |= detail::stateFill(sum, detail::Plane::value) & mask;
      carry = negate ? a && carry : (a && b) || (carry && propagate);
    }
    return {result, carry};
  }

  // Keep the native path small enough to inline without pulling the scalar loop
  // into every caller. Destinations start at LOW, so binary/error words only
  // need to write the plane they change.
  State addWord(const detail::ConstLogicPlanes left, const detail::ConstLogicPlanes right,
                const State carry, const std::size_t bits,
                const detail::LogicPlanes target, const std::size_t word,
                const bool negate = false) noexcept
  {
    if (carry == State::ERROR) {
      target[detail::Plane::nonBinary][word] = allBits;
      return carry;
    }
    const auto leftNonBinary =
        word < left.size() ? left[detail::Plane::nonBinary][word] : Word{0};
    const auto rightNonBinary =
        word < right.size() ? right[detail::Plane::nonBinary][word] : Word{0};
    if ((leftNonBinary | rightNonBinary) == 0 && carry != State::UNKNOWN) {
      const auto aValue = word < left.size() ? left[detail::Plane::value][word] : Word{0};
      const auto bValue =
          word < right.size() ? right[detail::Plane::value][word] : Word{0};
      const auto a                       = negate ? ~aValue : aValue;
      const auto sum                     = a + bValue;
      const auto withCarry               = sum + (carry == State::HIGH ? 1 : 0);
      const bool overflow                = sum < a || withCarry < sum;
      target[detail::Plane::value][word] = withCarry;
      return overflow ? State::HIGH : State::LOW;
    }
    const auto a   = word < left.size() ? left[word] : LogicWord{};
    const auto b   = word < right.size() ? right[word] : LogicWord{};
    const auto sum = addScalarWord(a, b, carry, bits, negate);
    target.set(word, sum.value);
    return sum.carry;
  }

  // Keep the range-copy loop separate from native single-word shifts.
  void shiftRange(const detail::ConstLogicPlanes source, const detail::LogicPlanes target,
                  const std::size_t size, const std::size_t distance, const bool right,
                  const State filler) noexcept
  {
    const auto from = right ? distance : 0;
    const auto to   = right ? 0 : distance;
    for (const auto plane : detail::planes) {
      detail::copyRange(source[plane], target[plane], from, to, size - distance);
      if (right && filler != State::LOW)
        detail::fillTail(target[plane], size - distance, size,
                         detail::stateFill(filler, plane));
    }
  }

}  // namespace

BusValue operator+(const BusValue& a, const BusValue& b)
{
  // Allocate width + 1 to hold the eventual carry-out without loss of precision.
  const auto width = std::max(a.size(), b.size()) + 1;
  BusValue   result(width);
  State      carry = State::LOW;

  auto       resultPlanes = BusValueAccess::planes(result);
  const auto aPlanes      = BusValueAccess::planes(a);
  const auto bPlanes      = BusValueAccess::planes(b);

  for (std::size_t word = 0; word < resultPlanes.size(); ++word) {
    carry = addWord(aPlanes, bPlanes, carry, std::min(wordBits, width - word * wordBits),
                    resultPlanes, word);
  }

  BusValueAccess::clearPadding(result);
  return result;
}

BusValue twosComplement(const BusValue& n)
{
  BusValue result(n.size());
  // Initial carry-in is 1, satisfying -n = ~n + 1.
  State carry = State::HIGH;

  const auto nPlanes      = BusValueAccess::planes(n);
  auto       resultPlanes = BusValueAccess::planes(result);

  for (std::size_t word = 0; word < resultPlanes.size(); ++word) {
    carry = addWord(nPlanes, {}, carry, std::min(wordBits, n.size() - word * wordBits),
                    resultPlanes, word, true);
  }

  BusValueAccess::clearPadding(result);
  return result;
}

std::partial_ordering compare(const BusValue& lhs, const BusValue& rhs,
                              const Signedness signedness)
{
  // A structural error in either bus destroys total ordering immediately.
  if (lhs.empty() || rhs.empty() || lhs.hasErrors() || rhs.hasErrors()) {
    return std::partial_ordering::unordered;
  }

  const auto width = std::max(lhs.size(), rhs.size());
  const auto words = detail::wordsForBits(width);

  // Helper resolving a bus to its scalar numeric bounds: [min, max].
  const auto endpoint = [signedness](const BusValue& value, const Bound bound) {
    const State sign   = value.back();
    const auto  planes = BusValueAccess::planes(value);

    // If the sign bit is unknown, the minimum bound treats it as negative (1),
    // and the maximum bound treats it as positive (0).
    const bool negative =
        signedness == Signedness::SIGNED
        && (sign == State::HIGH
            || ((sign == State::UNKNOWN || sign == State::HIGH_IMPEDANCE)
                && bound == Bound::lower));

    return NumericalBound{planes[detail::Plane::value],
                          planes[detail::Plane::nonBinary],
                          value.size(),
                          signedness,
                          bound,
                          negative};
  };

  // Interval Order Test:
  // 1. If lhs.min > rhs.max, then lhs > rhs for all possible resolutions.
  const auto lowerVsUpper =
      compareBounds(endpoint(lhs, Bound::lower), endpoint(rhs, Bound::upper), words);
  if (lowerVsUpper > 0) {
    return std::partial_ordering::greater;
  }

  // 2. If lhs.max < rhs.min, then lhs < rhs for all possible resolutions.
  const auto upperVsLower =
      compareBounds(endpoint(lhs, Bound::upper), endpoint(rhs, Bound::lower), words);
  if (upperVsLower < 0) {
    return std::partial_ordering::less;
  }

  // 3. If both endpoints match exactly, the two intervals have collapsed to identical
  // scalars.
  if (lowerVsUpper == 0 && upperVsLower == 0) {
    return std::partial_ordering::equivalent;
  }

  // 4. Otherwise, the intervals overlap: ordering is indeterminate.
  return std::partial_ordering::unordered;
}

BusValue shift(const BusValue& v, const ptrdiff_t amount, const Signedness signedness)
{
  if (v.empty() || amount == 0) {
    return v;
  }

  // Arithmetic right shift reproduces the sign bit; logical shifts fill with 0.
  const State filler =
      (amount > 0 && signedness == Signedness::SIGNED) ? v.back() : State::LOW;

  const auto distance = amount < 0 ? static_cast<std::size_t>(-(amount + 1)) + 1
                                   : static_cast<std::size_t>(amount);
  if (distance >= v.size()) {
    return BusValue(v.size(), filler);
  }

  const auto source = BusValueAccess::planes(v);
  // Small buses fit a native word; avoid range-copy setup in this common case.
  if (v.size() <= wordBits) {
    BusValue   result(v.size());
    const auto target = BusValueAccess::planes(result);
    const auto mask   = detail::tailMask(v.size());
    if (amount < 0) {
      for (const auto plane : detail::planes)
        target[plane][0] = (source[plane][0] << distance) & mask;
    } else {
      const auto extension = mask & ~detail::tailMask(v.size() - distance);
      for (const auto plane : detail::planes)
        target[plane][0] = (source[plane][0] >> distance)
                           | (detail::stateFill(filler, plane) & extension);
    }
    return result;
  }
  BusValue result(v.size());
  shiftRange(source, BusValueAccess::planes(result), v.size(), distance, amount > 0,
             filler);
  return result;
}

BusValue multiply(const BusValue& a, const BusValue& b, const Signedness signedness)
{
  if (a.empty() || b.empty()) {
    throw std::invalid_argument("Multiplication operands cannot be empty");
  }

  if (a.size() > BusValue::max_size() - b.size()) {
    throw std::length_error("Product width exceeds storage capacity");
  }

  const auto width = a.size() + b.size();

  // Fast-path: When all wires are deterministic binary, bypass gate simulation
  // and evaluate via arbitrary-precision binary integer arithmetic.
  if (a.isBinary() && b.isBinary()) {
    const BigInt product =
        integerFromBusValue(a, signedness) * integerFromBusValue(b, signedness);
    return busValueFromInteger(product, width);
  }

  // Accumulate gated partial products; subtract the signed multiplier's sign term.
  const auto aExtension = (signedness == Signedness::SIGNED) ? a.back() : State::LOW;
  auto       aExtended  = a;
  aExtended.resize(width, aExtension);

  BusValue accumulator(width, State::LOW);

  for (std::size_t index = 0; index < b.size(); ++index) {
    const State bitState = b[index];
    // 0 is the annihilator for AND: partial product is strictly 0 and contributes
    // nothing.
    if (bitState == State::LOW) {
      continue;
    }

    const auto intermediate = aExtended & bitState;
    auto       partial      = shift(intermediate, -static_cast<ptrdiff_t>(index));

    // Two's complement correction: the sign bit has negative numeric weight (-2^(N-1)).
    // Therefore, the final partial product must be subtracted (added via two's
    // complement).
    const bool isSignBit = (index == b.size() - 1);
    if (signedness == Signedness::SIGNED && isSignBit) {
      partial = twosComplement(partial);
    }

    accumulator = accumulator + partial;
    accumulator.resize(width);
  }

  return accumulator;
}

std::pair<BusValue, BusValue> divide(const BusValue& a, const BusValue& b,
                                     const Signedness signedness)
{
  if (a.empty() || b.empty()) {
    throw std::invalid_argument("Division operands cannot be empty");
  }

  if (b.isZero()) {
    throw std::invalid_argument("Division by zero in BusValue arithmetic");
  }

  // Errors and unknowns poison the entire quotient/remainder.
  if (a.hasErrors() || b.hasErrors()) {
    return {BusValue(a.size(), State::ERROR), BusValue(b.size(), State::ERROR)};
  }

  if (a.hasUnknowns() || b.hasUnknowns()) {
    return {BusValue(a.size(), State::UNKNOWN), BusValue(b.size(), State::UNKNOWN)};
  }

  // Binary fast path.
  const BigInt dividend = integerFromBusValue(a, signedness);
  const BigInt divisor  = integerFromBusValue(b, signedness);

  BigInt quotient;
  BigInt remainder;
  boost::multiprecision::divide_qr(dividend, divisor, quotient, remainder);

  return {busValueFromInteger(quotient, a.size()),
          busValueFromInteger(remainder, b.size())};
}

}  // namespace SILICON::core
