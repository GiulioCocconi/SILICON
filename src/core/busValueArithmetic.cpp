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
#include <utils/ranges_wrapper.hpp>

namespace SILICON::core {
namespace {
  using detail::allBits;
  using detail::BusValueAccess;
  using detail::Word;
  using detail::wordBits;
  enum class Bound { lower, upper };
  struct NumericalBound {
    std::span<const Word> values;
    std::span<const Word> nonBinary;
    std::size_t           size;
    Signedness            signedness;
    Bound                 bound;
    bool                  negative;
    Word                  word(std::size_t index) const noexcept
    {
      const auto extension = negative ? allBits : 0;
      if (index >= values.size())
        return extension;
      const auto unknown = nonBinary[index];
      auto       bits    = values[index] & ~unknown;
      if (bound == Bound::upper)
        bits |= unknown;
      if (index == values.size() - 1) {
        const auto signMask = Word{1} << ((size - 1) % wordBits);
        if (signedness == Signedness::SIGNED && (unknown & signMask) != 0)
          bits = bound == Bound::upper ? bits & ~signMask : bits | signMask;
        bits |= extension & ~detail::tailMask(size);
      }
      return bits;
    }
  };
  std::partial_ordering compareBounds(const NumericalBound& left,
                                      const NumericalBound& right, std::size_t words)
  {
    if (left.negative != right.negative)
      return left.negative ? std::partial_ordering::less : std::partial_ordering::greater;
    for (std::size_t word = words; word-- > 0;) {
      const auto a = left.word(word), b = right.word(word);
      if (a != b)
        return a < b ? std::partial_ordering::less : std::partial_ordering::greater;
    }
    return std::partial_ordering::equivalent;
  }
  struct WordSum {
    Word  value;
    State carry;
  };
  WordSum addBinaryWord(Word left, Word right, State carry) noexcept
  {
    const auto sum       = left + right;
    const auto withCarry = sum + (carry == State::HIGH);
    return {withCarry, sum < left || withCarry < sum ? State::HIGH : State::LOW};
  }
  WordSum negateBinaryWord(Word value, State carry) noexcept
  {
    const auto inverted = ~value;
    const auto sum      = inverted + (carry == State::HIGH);
    return {sum, sum < inverted ? State::HIGH : State::LOW};
  }
  State addScalarWord(const BusValue& a, const BusValue& b, BusValue& result,
                      std::size_t word, State carry, Word& errorBits)
  {
    const auto end = std::min(result.size(), (word + 1) * wordBits);
    for (std::size_t bit = word * wordBits; bit < end; ++bit) {
      if (carry == State::ERROR) {
        errorBits |= allBits << (bit % wordBits);
        break;
      }
      const State left      = bit < a.size() ? a[bit] : State::LOW;
      const State right     = bit < b.size() ? b[bit] : State::LOW;
      const auto  propagate = left ^ right;
      result[bit]           = propagate ^ carry;
      carry                 = (left && right) || (carry && propagate);
    }
    return carry;
  }
  State negateScalarWord(const BusValue& n, BusValue& result, std::size_t word,
                         State carry, Word& errorBits)
  {
    const auto end = std::min(n.size(), (word + 1) * wordBits);
    for (std::size_t bit = word * wordBits; bit < end; ++bit) {
      if (carry == State::ERROR) {
        errorBits |= allBits << (bit % wordBits);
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
  const auto width = std::max(a.size(), b.size()) + 1;
  BusValue   result(width);
  State      carry = State::LOW;

  auto       resultPlanes = BusValueAccess::planes(result);
  const auto aPlanes      = BusValueAccess::planes(a);
  const auto bPlanes      = BusValueAccess::planes(b);

  for (std::size_t word = 0; word < resultPlanes.size(); ++word) {
    if (carry == State::ERROR) {
      resultPlanes[detail::Plane::nonBinary][word] = allBits;
      continue;
    }
    const auto leftNonBinary =
        word < aPlanes.size() ? aPlanes[detail::Plane::nonBinary][word] : 0;
    const auto rightNonBinary =
        word < bPlanes.size() ? bPlanes[detail::Plane::nonBinary][word] : 0;
    if ((leftNonBinary | rightNonBinary) == 0 && carry != State::UNKNOWN) {
      const auto left  = word < aPlanes.size() ? aPlanes[detail::Plane::value][word] : 0;
      const auto right = word < bPlanes.size() ? bPlanes[detail::Plane::value][word] : 0;
      const auto sum   = addBinaryWord(left, right, carry);
      resultPlanes[detail::Plane::value][word] = sum.value;
      carry                                    = sum.carry;
      continue;
    }

    carry = addScalarWord(a, b, result, word, carry,
                          resultPlanes[detail::Plane::nonBinary][word]);
  }
  BusValueAccess::clearPadding(result);
  return result;
}

BusValue twosComplement(const BusValue& n)
{
  BusValue result(n.size());
  State    carry = State::HIGH;

  const auto nPlanes      = BusValueAccess::planes(n);
  auto       resultPlanes = BusValueAccess::planes(result);

  for (std::size_t word = 0; word < resultPlanes.size(); ++word) {
    if (carry == State::ERROR) {
      resultPlanes[detail::Plane::nonBinary][word] = allBits;
      continue;
    }
    if (nPlanes[detail::Plane::nonBinary][word] == 0 && carry != State::UNKNOWN) {
      const auto sum = negateBinaryWord(nPlanes[detail::Plane::value][word], carry);
      resultPlanes[detail::Plane::value][word] = sum.value;
      carry                                    = sum.carry;
      continue;
    }
    carry = negateScalarWord(n, result, word, carry,
                             resultPlanes[detail::Plane::nonBinary][word]);
  }
  BusValueAccess::clearPadding(result);
  return result;
}

std::partial_ordering compare(const BusValue& lhs, const BusValue& rhs,
                              const Signedness signedness)
{
  if (lhs.empty() || rhs.empty() || lhs.hasErrors() || rhs.hasErrors())
    return std::partial_ordering::unordered;

  const auto width    = std::max(lhs.size(), rhs.size());
  const auto words    = detail::wordsForBits(width);
  const auto endpoint = [signedness](const BusValue& value, Bound bound) {
    const State sign   = value.back();
    const auto  planes = BusValueAccess::planes(value);
    const bool  negative =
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
  const auto lowerVsUpper =
      compareBounds(endpoint(lhs, Bound::lower), endpoint(rhs, Bound::upper), words);
  if (lowerVsUpper == std::partial_ordering::greater)
    return std::partial_ordering::greater;
  const auto upperVsLower =
      compareBounds(endpoint(lhs, Bound::upper), endpoint(rhs, Bound::lower), words);
  if (upperVsLower == std::partial_ordering::less)
    return std::partial_ordering::less;
  if (lowerVsUpper == std::partial_ordering::equivalent
      && upperVsLower == std::partial_ordering::equivalent)
    return std::partial_ordering::equivalent;
  return std::partial_ordering::unordered;
}

BusValue shift(const BusValue& v, const ptrdiff_t amount, const Signedness signedness)
{
  if (v.empty() || amount == 0)
    return v;

  const State filler =
      amount > 0 && signedness == Signedness::SIGNED ? v.back() : State::LOW;
  // Avoid negating PTRDIFF_MIN and adding a large signed offset to an index.
  const auto distance = amount < 0 ? static_cast<std::size_t>(-(amount + 1)) + 1
                                   : static_cast<std::size_t>(amount);
  if (distance >= v.size())
    return BusValue(v.size(), filler);

  BusValue result(v.size());
  auto     resultPlanes = BusValueAccess::planes(result);
  detail::shiftPlanes(BusValueAccess::planes(v), resultPlanes, amount, filler, v.size());
  BusValueAccess::clearPadding(result);
  return result;
}

BusValue multiply(const BusValue& a, const BusValue& b, const Signedness signedness)
{
  if (a.empty() || b.empty())
    throw std::invalid_argument("BusValue multiplication arguments can't be empty");

  if (a.size() > BusValue::max_size() - b.size())
    throw std::length_error("BusValue product exceeds packed storage limit");
  const auto width = a.size() + b.size();
  if (a.isBinary() && b.isBinary()) {
    const BigInt product =
        integerFromBusValue(a, signedness) * integerFromBusValue(b, signedness);
    return busValueFromInteger(product, width);
  }

  const auto aExtension = (signedness == Signedness::SIGNED) ? a.back() : State::LOW;
  auto       aExtended  = a;
  aExtended.resize(width, aExtension);

  BusValue res(width, State::LOW);

  for (auto [index, s] : b | SILICON::views::enumerate) {
    // If s is LOW then the partial sum would be 0 and can be ignored
    if (s == State::LOW)
      continue;

    // The partial sum bit is 1 iff both operands bit are 1 (follow and semantics)
    const auto intermediateResult = aExtended & s;

    // Calculate the partial sum
    auto partial = shift(intermediateResult, -index);

    // In two's complement, the sign bit has negative weight.
    const bool isSignBit = index == static_cast<long>(b.size() - 1);
    if (signedness == Signedness::SIGNED && isSignBit)
      partial = twosComplement(partial);

    res = res + partial;
    res.resize(width);
  }

  return res;
}

std::pair<BusValue, BusValue> divide(const BusValue& a, const BusValue& b,
                                     Signedness signedness)
{
  if (a.empty() || b.empty())
    throw std::invalid_argument("BusValue division arguments can't be empty");

  if (b.isZero())
    throw std::invalid_argument("BusValue division by 0");

  if (a.hasErrors() || b.hasErrors())
    return {BusValue(a.size(), State::ERROR), BusValue(b.size(), State::ERROR)};

  if (a.hasUnknowns() || b.hasUnknowns())
    return {BusValue(a.size(), State::UNKNOWN), BusValue(b.size(), State::UNKNOWN)};

  const BigInt dividend = integerFromBusValue(a, signedness);
  const BigInt divisor  = integerFromBusValue(b, signedness);

  BigInt quotient;
  BigInt remainder;
  boost::multiprecision::divide_qr(dividend, divisor, quotient, remainder);

  return {busValueFromInteger(quotient, a.size()),
          busValueFromInteger(remainder, b.size())};
}

}  // namespace SILICON::core
