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
#include <ranges>
#include <span>
#include <utility>

#include <utils/num_formatting.hpp>

namespace SILICON::core {
namespace {

  using detail::allBits;
  using detail::BusValueAccess;
  using detail::Word;
  using detail::wordBits;

  enum class Bound { lower, upper };

  // When a bus vector contains unknown (X) or high-impedance (Z) bits, it does not
  // represent a single scalar quantity; it represents a set or range of possible numeric
  // values:
  //   Value in [LowerBound, UpperBound]
  // NumericalBound synthesizes either the lowest or highest possible binary integer
  // that a partially unknown vector could evaluate to.
  struct NumericalBound {
    std::span<const Word> values;
    std::span<const Word> nonBinary;
    std::size_t           size;
    Signedness            signedness;
    Bound                 bound;
    bool                  negative;

    // Materializes the 64-bit slice at `index` corresponding to the chosen extremal
    // bound.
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

        // In two's complement, the sign bit carries negative weight (-2^(N-1)):
        //   - Setting the sign bit to 1 makes the number negative (minimizing it -> Lower
        //   Bound).
        //   - Setting the sign bit to 0 makes the number positive (maximizing it -> Upper
        //   Bound).
        // If the sign bit is unknown, we invert the standard bound assignment.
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
  [[nodiscard]] std::partial_ordering compareBounds(const NumericalBound& left,
                                                    const NumericalBound& right,
                                                    const std::size_t     words) noexcept
  {
    if (left.negative != right.negative) {
      return left.negative ? std::partial_ordering::less : std::partial_ordering::greater;
    }

    for (std::size_t word = words; word-- > 0;) {
      const auto a = left.word(word);
      const auto b = right.word(word);
      if (a != b) {
        return a < b ? std::partial_ordering::less : std::partial_ordering::greater;
      }
    }
    return std::partial_ordering::equivalent;
  }

  struct WordSum {
    Word  value;
    State carry;
  };

  // Hardware acceleration fast-path: computes 64 bits of pure binary addition with carry
  // using native CPU integer arithmetic, avoiding single-bit simulation loops.
  [[nodiscard]] WordSum addBinaryWord(const Word left, const Word right,
                                      const State carry) noexcept
  {
    const auto sum       = left + right;
    const auto withCarry = sum + (carry == State::HIGH ? 1 : 0);
    const bool overflow  = (sum < left) || (withCarry < sum);
    return {withCarry, overflow ? State::HIGH : State::LOW};
  }

  // Fast-path 64-bit binary two's complement inversion: ~value + carry.
  [[nodiscard]] WordSum negateBinaryWord(const Word value, const State carry) noexcept
  {
    const auto inverted = ~value;
    const auto sum      = inverted + (carry == State::HIGH ? 1 : 0);
    return {sum, sum < inverted ? State::HIGH : State::LOW};
  }

  // Fallback bit-by-bit full-adder loop for 64-bit slices containing meta-states (X, Z,
  // E). Applies standard full-adder logic over Kleene multi-valued logic:
  //   Sum   = A ^ B ^ Carry
  //   Carry = (A & B) | (Carry & (A ^ B))
  State addScalarWord(const BusValue& a, const BusValue& b, BusValue& result,
                      const std::size_t word, State carry, Word& errorBits)
  {
    const auto end = std::min(result.size(), (word + 1) * wordBits);
    for (std::size_t bit = word * wordBits; bit < end; ++bit) {
      // Structural error states poison the rest of the ripple chain.
      if (carry == State::ERROR) {
        errorBits |= (allBits << (bit % wordBits));
        break;
      }
      const State left      = bit < a.size() ? a[bit] : State::LOW;
      const State right     = bit < b.size() ? b[bit] : State::LOW;
      const auto  propagate = left ^ right;

      result[bit] = propagate ^ carry;
      carry       = (left && right) || (carry && propagate);
    }
    return carry;
  }

  // Fallback bit-by-bit two's complement negation loop for slices containing meta-states.
  State negateScalarWord(const BusValue& n, BusValue& result, const std::size_t word,
                         State carry, Word& errorBits)
  {
    const auto end = std::min(n.size(), (word + 1) * wordBits);
    for (std::size_t bit = word * wordBits; bit < end; ++bit) {
      if (carry == State::ERROR) {
        errorBits |= (allBits << (bit % wordBits));
        break;
      }
      const auto inverted = !n[bit];
      result[bit]         = inverted ^ carry;
      carry               = inverted && carry;
    }
    return carry;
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

  // Hybrid Word/Bit Ripple Addition:
  // Words with purely binary inputs (0 or 1) execute via native 64-bit integer addition.
  // Words contaminated by X, Z, or E fall back to 3-valued bit-level simulation.
  for (std::size_t word = 0; word < resultPlanes.size(); ++word) {
    if (carry == State::ERROR) {
      resultPlanes.nonBinary[word] = allBits;
      continue;
    }

    const auto leftNonBinary  = word < aPlanes.size() ? aPlanes.nonBinary[word] : Word{0};
    const auto rightNonBinary = word < bPlanes.size() ? bPlanes.nonBinary[word] : Word{0};

    if ((leftNonBinary | rightNonBinary) == 0 && carry != State::UNKNOWN) {
      const auto left          = word < aPlanes.size() ? aPlanes.value[word] : Word{0};
      const auto right         = word < bPlanes.size() ? bPlanes.value[word] : Word{0};
      const auto sum           = addBinaryWord(left, right, carry);
      resultPlanes.value[word] = sum.value;
      carry                    = sum.carry;
      continue;
    }

    carry = addScalarWord(a, b, result, word, carry, resultPlanes.nonBinary[word]);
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
    if (carry == State::ERROR) {
      resultPlanes.nonBinary[word] = allBits;
      continue;
    }

    // Fast-path: negate pure binary words directly with ALU operations.
    if (nPlanes.nonBinary[word] == 0 && carry != State::UNKNOWN) {
      const auto sum           = negateBinaryWord(nPlanes.value[word], carry);
      resultPlanes.value[word] = sum.value;
      carry                    = sum.carry;
      continue;
    }

    carry = negateScalarWord(n, result, word, carry, resultPlanes.nonBinary[word]);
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

    return NumericalBound{planes.value, planes.nonBinary, value.size(), signedness,
                          bound,        negative};
  };

  // Interval Order Test:
  // 1. If lhs.min > rhs.max, then lhs > rhs for all possible resolutions.
  const auto lowerVsUpper =
      compareBounds(endpoint(lhs, Bound::lower), endpoint(rhs, Bound::upper), words);
  if (lowerVsUpper == std::partial_ordering::greater) {
    return std::partial_ordering::greater;
  }

  // 2. If lhs.max < rhs.min, then lhs < rhs for all possible resolutions.
  const auto upperVsLower =
      compareBounds(endpoint(lhs, Bound::upper), endpoint(rhs, Bound::lower), words);
  if (upperVsLower == std::partial_ordering::less) {
    return std::partial_ordering::less;
  }

  // 3. If both endpoints match exactly, the two intervals have collapsed to identical
  // scalars.
  if (lowerVsUpper == std::partial_ordering::equivalent
      && upperVsLower == std::partial_ordering::equivalent) {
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

  BusValue result(v.size());
  auto     resultPlanes = BusValueAccess::planes(result);
  detail::shiftPlanes(BusValueAccess::planes(v), resultPlanes, amount, filler, v.size());
  BusValueAccess::clearPadding(result);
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

  // Multi-state Shift-and-Add (Baugh-Wooley structure):
  // Accumulates partial products while maintaining multi-valued Kleene logic.
  const auto aExtension = (signedness == Signedness::SIGNED) ? a.back() : State::LOW;
  auto       aExtended  = a;
  aExtended.resize(width, aExtension);

  BusValue accumulator(width, State::LOW);

  for (auto [index, bitState] : std::views::enumerate(b)) {
    // 0 is the annihilator for AND: partial product is strictly 0 and contributes
    // nothing.
    if (bitState == State::LOW) {
      continue;
    }

    // Gating: computes partial product word (aExtended & bitState).
    // If bitState is UNKNOWN, the entire partial product degrades to UNKNOWN.
    const auto intermediate = aExtended & bitState;
    auto       partial      = shift(intermediate, -static_cast<ptrdiff_t>(index));

    // Two's complement correction: the sign bit has negative numeric weight (-2^(N-1)).
    // Therefore, the final partial product must be subtracted (added via two's
    // complement).
    const bool isSignBit = (index == static_cast<std::ptrdiff_t>(b.size() - 1));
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
