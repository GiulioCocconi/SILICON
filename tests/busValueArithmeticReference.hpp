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

#pragma once

// Frozen scalar algorithms for differential tests and before/after benchmarks.
#include <algorithm>
#include <boost/multiprecision/cpp_int.hpp>
#include <boost/multiprecision/cpp_int/import_export.hpp>
#include <core/busValueArithmetic.hpp>
#include <core/wire.hpp>
#include <core/wireUtils.hpp>
#include <ranges>
#include <utils/num_formatting.hpp>
#include <utils/ranges_wrapper.hpp>
#include <vector>

namespace SILICON::reference {
using namespace core;

inline BusValue fromInteger(const BigInt& value, const std::size_t width)
{
  BusValue result(width, State::LOW);
  if (width == 0)
    return result;

  const BigInt               bitPattern = value & ((BigInt{1} << width) - 1);
  std::vector<unsigned char> bits;
  boost::multiprecision::export_bits(bitPattern, std::back_inserter(bits), 1, false);
  std::ranges::transform(
      bits | std::views::take(width), result.begin(),
      [](const unsigned char bit) { return bit == 0 ? State::LOW : State::HIGH; });
  return result;
}

inline BigInt toInteger(const BusValue& value, const Signedness signedness)
{
  if (value.empty())
    return 0;

  if (!value.isBinary())
    throw std::invalid_argument("Bus values must contain only 0 or 1 to form an integer");

  std::vector<unsigned char> bits;
  bits.reserve(value.size());
  std::ranges::transform(value, std::back_inserter(bits),
                         [](const State state) { return state == State::HIGH; });

  BigInt result;

  boost::multiprecision::import_bits(result, bits.begin(), bits.end(), 1, false);

  if (signedness == Signedness::SIGNED && value.back() == State::HIGH)
    result -= BigInt{1} << value.size();

  return result;
}

inline BusValue add(const BusValue& a, const BusValue& b)
{
  // +1 safely accommodates the maximum possible carry-out bit
  const auto width = std::max(a.size(), b.size()) + 1;

  BusValue       res  = wireUtils::normalizeBusValue(a, width);
  const BusValue extB = wireUtils::normalizeBusValue(b, width);

  auto carry = State::LOW;

  for (auto&& [idx, s] : res | SILICON::views::enumerate) {
    const State valA = s;
    const State valB = extB[idx];

    s     = valA ^ valB ^ carry;
    carry = (valA && valB) || (carry && (valA ^ valB));
  }

  return res;
}

inline BusValue negate(const BusValue& n)
{
  BusValue res = !n;

  State carry = State::HIGH;

  for (auto s : res) {
    const State currentBit = s;

    s     = currentBit ^ carry;
    carry = currentBit && carry;
  }

  return res;
}

inline std::partial_ordering compare(const BusValue& lhs, const BusValue& rhs,
                                     const Signedness signedness)
{
  if (lhs.hasErrors() || rhs.hasErrors() || lhs.empty() || rhs.empty())
    return std::partial_ordering::unordered;

  // Helper: if the value contains unknowns then the value can express a range of states
  const auto bounds = [signedness](const BusValue& value) {
    BusValue min = value;
    BusValue max = value;

    for (std::size_t i = 0; i < value.size(); ++i) {
      if (value[i] != State::UNKNOWN && value[i] != State::HIGH_IMPEDANCE)
        continue;

      const bool isSignBit = signedness == Signedness::SIGNED && i == value.size() - 1;

      min[i] = isSignBit ? State::HIGH : State::LOW;
      max[i] = isSignBit ? State::LOW : State::HIGH;
    }

    return std::pair{std::move(min), std::move(max)};
  };

  // Helper: get the ordering for known values (no unknown state)
  const auto compareKnown = [signedness](const BusValue& lhs, const BusValue& rhs) {
    if (signedness == Signedness::SIGNED && lhs.back() != rhs.back()) {
      return lhs.back() == State::HIGH ? std::partial_ordering::less
                                       : std::partial_ordering::greater;
    }

    for (std::size_t i = lhs.size(); i-- > 0;) {
      if (lhs[i] == rhs[i])
        continue;

      return lhs[i] == State::HIGH ? std::partial_ordering::greater
                                   : std::partial_ordering::less;
    }

    return std::partial_ordering::equivalent;
  };

  auto [aMin, aMax] = bounds(lhs);
  auto [bMin, bMax] = bounds(rhs);

  const auto width = std::max(lhs.size(), rhs.size());

  const auto extend = [signedness, width](const BusValue& value) {
    const State extension = signedness == Signedness::SIGNED ? value.back() : State::LOW;

    return wireUtils::normalizeBusValue(value, width, extension);
  };

  aMin = extend(aMin);
  aMax = extend(aMax);
  bMin = extend(bMin);
  bMax = extend(bMax);

  if (compareKnown(aMin, bMax) == std::partial_ordering::greater)
    return std::partial_ordering::greater;

  if (compareKnown(aMax, bMin) == std::partial_ordering::less)
    return std::partial_ordering::less;

  // It should not happen but just to be sure...
  [[unlikely]] if (aMin == aMax && bMin == bMax
                   && compareKnown(aMin, bMin) == std::partial_ordering::equivalent) {
    return std::partial_ordering::equivalent;
  }

  return std::partial_ordering::unordered;
}

inline BusValue shift(const BusValue& v, const ptrdiff_t amount,
                      const Signedness signedness)
{
  if (v.empty() || amount == 0)
    return v;

  BusValue res = v;

  const State filler =
      amount > 0 && signedness == Signedness::SIGNED ? v.back() : State::LOW;

  for (auto&& [index, value] : SILICON::views::enumerate(res)) {
    const ptrdiff_t source = index + amount;

    const bool sourceInBounds = source >= 0 && source < std::ssize(v);

    value = sourceInBounds ? v[source] : filler;
  }

  return res;
}

inline BusValue multiply(const BusValue& a, const BusValue& b,
                         const Signedness signedness)
{
  if (a.empty() || b.empty())
    throw std::invalid_argument("BusValue multiplication arguments can't be empty");

  const auto width      = a.size() + b.size();
  const auto aExtension = (signedness == Signedness::SIGNED) ? a.back() : State::LOW;
  const auto aExtended  = wireUtils::normalizeBusValue(a, width, aExtension);

  BusValue res(width, State::LOW);

  for (auto [index, s] : b | SILICON::views::enumerate) {
    // If s is LOW then the partial sum would be 0 and can be ignored
    if (s == State::LOW)
      continue;

    // The partial sum bit is 1 iff both operands bit are 1 (follow and semantics)
    const auto intermediateResult = aExtended & s;

    // Calculate the partial sum
    auto partial = reference::shift(intermediateResult, -index, Signedness::UNSIGNED);

    // In two's complement, the sign bit has negative weight.
    const bool isSignBit = index == static_cast<long>(b.size() - 1);
    if (signedness == Signedness::SIGNED && isSignBit)
      partial = reference::negate(partial);

    res = wireUtils::normalizeBusValue(reference::add(res, partial), width);
  }

  return res;
}

inline std::pair<BusValue, BusValue> divide(const BusValue& a, const BusValue& b,
                                            Signedness signedness)
{
  if (a.empty() || b.empty())
    throw std::invalid_argument("BusValue division arguments can't be empty");

  if (std::ranges::all_of(b, [](const auto s) { return s == State::LOW; })) {
    throw std::invalid_argument("BusValue division by 0");
  }

  if (a.hasErrors() || b.hasErrors())
    return {BusValue(a.size(), State::ERROR), BusValue(b.size(), State::ERROR)};

  if (a.hasUnknowns() || b.hasUnknowns())
    return {BusValue(a.size(), State::UNKNOWN), BusValue(b.size(), State::UNKNOWN)};

  const BigInt dividend = reference::toInteger(a, signedness);
  const BigInt divisor  = reference::toInteger(b, signedness);

  BigInt quotient;
  BigInt remainder;
  boost::multiprecision::divide_qr(dividend, divisor, quotient, remainder);

  return {reference::fromInteger(quotient, a.size()),
          reference::fromInteger(remainder, b.size())};
}

}  // namespace SILICON::reference
