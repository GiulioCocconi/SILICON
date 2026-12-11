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

#include "wire.hpp"

#include <algorithm>
#include <ranges>
#include <stdexcept>
#include <utility>

#include <core/wireUtils.hpp>
#include <logging/logger.hpp>

#include <utils/num_formatting.hpp>
#include <utils/ranges_wrapper.hpp>

namespace SILICON::core {

State operator&&(const State& a, const State& b)
{
  if (a == State::HIGH && b == State::HIGH)
    return State::HIGH;
  if (a == State::ERROR || b == State::ERROR)
    return State::ERROR;
  if (a == State::LOW || b == State::LOW)
    return State::LOW;
  return State::UNKNOWN;
}

State operator||(const State& a, const State& b)
{
  if (a == State::LOW && b == State::LOW)
    return State::LOW;
  if (a == State::ERROR || b == State::ERROR)
    return State::ERROR;
  if (a == State::HIGH || b == State::HIGH)
    return State::HIGH;
  return State::UNKNOWN;
}

State operator!(const State& a)
{
  if (a == State::ERROR)
    return State::ERROR;
  if (a == State::UNKNOWN)
    return State::UNKNOWN;
  if (a == State::LOW)
    return State::HIGH;
  return State::LOW;
}

State operator^(const State& a, const State& b)
{
  if (a == State::ERROR || b == State::ERROR)
    return State::ERROR;
  if (a == State::UNKNOWN || b == State::UNKNOWN)
    return State::UNKNOWN;
  if (a != b)
    return State::HIGH;
  return State::LOW;
}

std::string to_str(State s)
{
  switch (s) {
    case State::HIGH: return "HIGH";
    case State::LOW: return "LOW";
    case State::UNKNOWN: return "UNKNOWN";
    case State::ERROR: return "ERROR";
  }
  throw std::logic_error("Unhandled State enum value");
}

}  // namespace SILICON::core

namespace SILICON::wireUtils {

using namespace SILICON::core;

bool busValueOverflowsWidth(const BusValue& value, const std::size_t width)
{
  return !fitsUnsigned(value, width);
}

bool fitsUnsigned(const BusValue& value, const std::size_t width)
{
  return value.size() <= width
         || std::ranges::all_of(value.begin() + static_cast<std::ptrdiff_t>(width),
                                value.end(),
                                [](const State state) { return state == State::LOW; });
}

bool fitsSigned(const BusValue& value, const std::size_t width)
{
  if (value.empty() || width == 0)
    return false;
  if (value.size() <= width)
    return true;

  const State sign = value[width - 1];
  if (!isKnownBinary(sign))
    return false;

  return std::ranges::all_of(value.begin() + static_cast<std::ptrdiff_t>(width),
                             value.end(),
                             [sign](const State state) { return state == sign; });
}

BusValue normalizeBusValue(const BusValue& value, const std::size_t width,
                           const State extension)
{
  BusValue normalized(value.begin(),
                      value.begin()
                          + static_cast<std::ptrdiff_t>(std::min(value.size(), width)));
  normalized.resize(width, extension);
  return normalized;
}

bool busWillChangeToValue(const Bus& bus, const BusValue& value)
{
  return bus.getCurrentValue() != normalizeBusValue(value, bus.size());
}

bool mayBe(const State actual, const State expected)
{
  return actual == expected || !isKnownBinary(actual);
}

State normalizeBinaryOrUnknown(const State state)
{
  return isKnownBinary(state) ? state : State::UNKNOWN;
}

}  // namespace SILICON::wireUtils

namespace SILICON::core {

Wire::Wire()
{
  this->id           = nextId.fetch_add(1, std::memory_order_relaxed);
  this->currentState = State::ERROR;
}

Wire::Wire(State s)
{
  this->id           = nextId.fetch_add(1, std::memory_order_relaxed);
  this->currentState = s;
}

Wire::Wire(const uint64_t id, const State s) : currentState(s), id(id)
{
  auto next = nextId.load(std::memory_order_relaxed);
  while (next <= id
         && !nextId.compare_exchange_weak(next, id + 1, std::memory_order_relaxed)) {}
}

Wire::Wire(const Wire& other)
  : currentState(other.getCurrentState()),
    authorizedComponent(other.authorizedComponent),
    id(other.id)
{
  // Wire copies intentionally retain identity to preserve existing Bus initializer-list
  // semantics. Only the state transfer needs special handling because it is atomic.
}

Wire& Wire::operator=(const Wire& other)
{
  if (this == &other)
    return *this;

  currentState.store(other.getCurrentState(), std::memory_order_relaxed);
  authorizedComponent = other.authorizedComponent;
  id                  = other.id;
  return *this;
}

State Wire::getCurrentState() const
{
  // State synchronization does not order other wire fields; simulation topology and
  // authorization are immutable while the UI concurrently reads state for painting.
  return this->currentState.load(std::memory_order_relaxed);
}

void Wire::forceSetCurrentState(const State newState)
{
  this->currentState.store(newState, std::memory_order_relaxed);
}

void Wire::clearAuthorizedComponent()
{
  this->authorizedComponent.reset();
}

void Wire::forceSetCurrentState(const State              newState,
                                const Component_weakPtr& authorizedBy)
{
  this->authorizedComponent = authorizedBy;
  this->currentState.store(newState, std::memory_order_relaxed);
}

void Wire::setCurrentState(const State newState, const Component_weakPtr& requestedBy)
{
  // Every wire has a mechanism to detect graphs error: the component that
  // controls the wire can be only one at a time and it's stored in the
  // authorizedComponent pointer. If another component tries to modify its
  // status then the wire go into the ERROR state, since the graph is malformed.
  if (!this->authorizedComponent.lock())
    this->authorizedComponent = requestedBy;

  const bool changeIsAuthorized = this->authorizedComponent.lock() == requestedBy.lock();

  if (!changeIsAuthorized) {
    static const SILICON::logging::Logger log("wire");
    log.error("Unauthorized wire state change detected");
  }

  this->forceSetCurrentState(changeIsAuthorized ? newState : State::ERROR);
}

void Wire::safeSetCurrentState(const std::weak_ptr<Wire>& w, State newState,
                               const Component_weakPtr& requestedBy)
{
  if (const auto lockedWire = w.lock()) {
    lockedWire->setCurrentState(newState, requestedBy);
  }
}

State Wire::safeGetCurrentState(const std::weak_ptr<Wire>& w)
{
  const auto lockedWire = w.lock();
  return lockedWire ? lockedWire->getCurrentState() : State::ERROR;
}

BusValue operator+(const BusValue& a, const BusValue& b)
{
  const auto width = std::max(a.size(), b.size()) + 1;
  BusValue   result(width);
  State      carry = State::LOW;

  for (std::size_t word = 0; word < result.usedWords(); ++word) {
    if (carry == State::ERROR) {
      result.nonBinaryPlane()[word] = ~std::uint64_t{0};
      continue;
    }
    const auto leftNonBinary  = word < a.usedWords() ? a.nonBinaryPlane()[word] : 0;
    const auto rightNonBinary = word < b.usedWords() ? b.nonBinaryPlane()[word] : 0;
    if ((leftNonBinary | rightNonBinary) == 0 && carry != State::UNKNOWN) {
      const auto left           = word < a.usedWords() ? a.valuePlane()[word] : 0;
      const auto right          = word < b.usedWords() ? b.valuePlane()[word] : 0;
      const auto sum            = left + right;
      const auto withCarry      = sum + (carry == State::HIGH);
      result.valuePlane()[word] = withCarry;
      carry = sum < left || withCarry < sum ? State::HIGH : State::LOW;
      continue;
    }

    // Only words involving a non-binary state need scalar carry propagation.
    const auto end = std::min(width, (word + 1) * 64);
    for (std::size_t bit = word * 64; bit < end; ++bit) {
      if (carry == State::ERROR) {
        result.nonBinaryPlane()[word] |= ~std::uint64_t{0} << (bit % 64);
        break;
      }
      const State left      = bit < a.size() ? a[bit] : State::LOW;
      const State right     = bit < b.size() ? b[bit] : State::LOW;
      const auto  propagate = left ^ right;
      result[bit]           = propagate ^ carry;
      carry                 = (left && right) || (carry && propagate);
    }
  }
  result.clearPadding();
  return result;
}

BusValue twosComplement(const BusValue& n)
{
  BusValue result(n.size());
  State    carry = State::HIGH;
  for (std::size_t word = 0; word < n.usedWords(); ++word) {
    if (carry == State::ERROR) {
      result.nonBinaryPlane()[word] = ~std::uint64_t{0};
      continue;
    }
    if (n.nonBinaryPlane()[word] == 0 && carry != State::UNKNOWN) {
      const auto inverted       = ~n.valuePlane()[word];
      const auto sum            = inverted + (carry == State::HIGH);
      result.valuePlane()[word] = sum;
      carry                     = sum < inverted ? State::HIGH : State::LOW;
      continue;
    }
    const auto end = std::min(n.size(), (word + 1) * 64);
    for (std::size_t bit = word * 64; bit < end; ++bit) {
      if (carry == State::ERROR) {
        result.nonBinaryPlane()[word] |= ~std::uint64_t{0} << (bit % 64);
        break;
      }
      const auto inverted = !n[bit];
      result[bit]         = inverted ^ carry;
      carry               = inverted && carry;
    }
  }
  result.clearPadding();
  return result;
}

std::partial_ordering compare(const BusValue& lhs, const BusValue& rhs,
                              const Signedness signedness)
{
  if (lhs.empty() || rhs.empty() || lhs.hasErrors() || rhs.hasErrors())
    return std::partial_ordering::unordered;

  const auto  width         = std::max(lhs.size(), rhs.size());
  const auto  words         = BusValue::wordCount(width);
  const State leftSign      = lhs.back();
  const State rightSign     = rhs.back();
  const auto  negativeBound = [signedness](State sign, bool upper) {
    if (signedness == Signedness::UNSIGNED)
      return false;
    // An unknown sign is HIGH at the lower bound and LOW at the upper bound.
    return sign == State::HIGH || (sign == State::UNKNOWN && !upper);
  };
  const auto boundWord = [signedness](const BusValue& value, std::size_t word, bool upper,
                                      bool negative) {
    const auto extension = negative ? ~std::uint64_t{0} : 0;
    if (word >= value.usedWords())
      return extension;
    auto bits = value.valuePlane()[word];
    if (upper)
      bits |= value.specialPlane()[word];
    if (word == value.usedWords() - 1) {
      const auto signMask = std::uint64_t{1} << ((value.size() - 1) % 64);
      if (signedness == Signedness::SIGNED
          && (value.specialPlane()[word] & signMask) != 0) {
        bits = upper ? bits & ~signMask : bits | signMask;
      }
      bits |= extension & ~BusValue::tailMask(value.size());
    }
    return bits;
  };
  const auto compareBounds = [&](bool leftUpper, bool rightUpper) {
    const bool leftNegative  = negativeBound(leftSign, leftUpper);
    const bool rightNegative = negativeBound(rightSign, rightUpper);
    if (leftNegative != rightNegative)
      return leftNegative ? std::partial_ordering::less : std::partial_ordering::greater;
    for (std::size_t word = words; word-- > 0;) {
      const auto left  = boundWord(lhs, word, leftUpper, leftNegative);
      const auto right = boundWord(rhs, word, rightUpper, rightNegative);
      if (left != right)
        return left < right ? std::partial_ordering::less
                            : std::partial_ordering::greater;
    }
    return std::partial_ordering::equivalent;
  };

  const auto lowerVsUpper = compareBounds(false, true);
  if (lowerVsUpper == std::partial_ordering::greater)
    return std::partial_ordering::greater;
  const auto upperVsLower = compareBounds(true, false);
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

  BusValue   result(v.size());
  const auto wordOffset = distance / 64;
  const auto bitOffset  = distance % 64;
  const auto words      = v.usedWords();
  const auto shiftPlane = [&](const std::uint64_t* source, std::uint64_t* target,
                              const bool fill) {
    const auto extension = fill ? ~std::uint64_t{0} : 0;
    if (amount > 0) {
      const auto sourceWord = [&](const std::size_t word) {
        if (word >= words)
          return extension;
        auto bits = source[word];
        if (word == words - 1)
          bits |= extension & ~BusValue::tailMask(v.size());
        return bits;
      };
      for (std::size_t word = 0; word < words; ++word) {
        target[word] = sourceWord(word + wordOffset) >> bitOffset;
        if (bitOffset != 0)
          target[word] |= sourceWord(word + wordOffset + 1) << (64 - bitOffset);
      }
    } else {
      for (std::size_t word = wordOffset; word < words; ++word) {
        target[word] = source[word - wordOffset] << bitOffset;
        if (bitOffset != 0 && word > wordOffset)
          target[word] |= source[word - wordOffset - 1] >> (64 - bitOffset);
      }
    }
  };
  const auto fillBits = std::to_underlying(filler);
  shiftPlane(v.nonBinaryPlane(), result.nonBinaryPlane(), (fillBits & 0b100) != 0);
  shiftPlane(v.specialPlane(), result.specialPlane(), (fillBits & 0b010) != 0);
  shiftPlane(v.valuePlane(), result.valuePlane(), (fillBits & 0b001) != 0);
  result.clearPadding();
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
  const auto aExtended  = wireUtils::normalizeBusValue(a, width, aExtension);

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

  bool divisorIsZero = true;
  for (std::size_t word = 0; word < b.usedWords(); ++word)
    if ((b.nonBinaryPlane()[word] | b.specialPlane()[word] | b.valuePlane()[word]) != 0) {
      divisorIsZero = false;
      break;
    }
  if (divisorIsZero) {
    throw std::invalid_argument("BusValue division by 0");
  }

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

Bus::Bus(const unsigned short size)
{
  this->busData.reserve(size);
  for (unsigned short i = 0; i < size; i++)
    this->busData.push_back(std::make_shared<Wire>(State::UNKNOWN));
}

void Bus::setSize(const unsigned short size)
{
  const size_t oldSize = this->busData.size();
  this->busData.resize(size);
  for (size_t i = oldSize; i < size; i++)
    this->busData[i] = std::make_shared<Wire>(State::UNKNOWN);
}

Bus::Bus(std::vector<Wire_ptr> busData)
{
  this->busData = std::move(busData);
}

Bus::Bus(std::initializer_list<Wire_ptr> initList)
  : busData(initList.begin(), initList.end())
{
}

Bus::Bus(std::initializer_list<Wire> initList) : busData(initList.size())
{
  size_t i = 0;
  for (const auto& val : initList) {
    busData[i++] = std::make_shared<Wire>(val);
  }
}

bool Bus::forceSetCurrentValue(const BusValue& value)
{
  const auto normalized = SILICON::wireUtils::normalizeBusValue(value, size());
  for (auto i = 0uz; i < size(); ++i) {
    const auto currentWire = this->busData[i];

    if (!currentWire)
      continue;

    currentWire->forceSetCurrentState(normalized[i]);
  }
  return SILICON::wireUtils::busValueOverflowsWidth(value, size());
}

bool Bus::forceSetCurrentValue(const BusValue&          value,
                               const Component_weakPtr& authorizedBy)
{
  const auto normalized = SILICON::wireUtils::normalizeBusValue(value, size());
  for (auto i = 0uz; i < size(); ++i) {
    const auto currentWire = this->busData[i];

    if (!currentWire)
      continue;

    currentWire->forceSetCurrentState(normalized[i], authorizedBy);
  }
  return SILICON::wireUtils::busValueOverflowsWidth(value, size());
}

bool Bus::setCurrentValue(const BusValue& value, const Component_weakPtr& requestedBy)
{
  const auto normalized = SILICON::wireUtils::normalizeBusValue(value, size());
  for (auto i = 0uz; i < size(); ++i) {
    const auto currentWire = this->busData[i];

    if (!currentWire)
      continue;

    Wire::safeSetCurrentState(currentWire, normalized[i], requestedBy);
  }
  return SILICON::wireUtils::busValueOverflowsWidth(value, size());
}

BusValue Bus::getCurrentValue() const
{
  return this->busData | std::views::transform([](const auto& wire) {
           return Wire::safeGetCurrentState(wire);
         })
         | std::ranges::to<BusValue>();
}

bool Bus::isInErrorState() const
{
  return std::ranges::any_of(busData, [](const auto& el) {
    return Wire::safeGetCurrentState(el) == State::ERROR;
  });
}

bool Bus::hasUnknowns() const
{
  return std::ranges::any_of(busData, [](const auto& el) {
    return Wire::safeGetCurrentState(el) == State::UNKNOWN;
  });
}

bool Bus::sharesWireWith(const Bus& other) const
{
  for (const auto& localWire : busData) {
    if (!localWire)
      continue;

    for (const auto& otherWire : other.busData) {
      if (otherWire && localWire.get() == otherWire.get())
        return true;
    }
  }
  return false;
}

std::strong_ordering Bus::operator<=>(const Bus& other) const
{
  return std::lexicographical_compare_three_way(
      busData.begin(), busData.end(), other.busData.begin(), other.busData.end(),
      [](const auto& a, const auto& b) {
        if (!a && !b)
          return std::strong_ordering::equal;
        if (!a)
          return std::strong_ordering::less;
        if (!b)
          return std::strong_ordering::greater;

        return a->getId() <=> b->getId();
      });
}

bool Bus::operator==(const Bus& other) const
{
  return std::ranges::equal(busData, other.busData, [](const auto& a, const auto& b) {
    return a.get() == b.get();
  });
}

}  // namespace SILICON::core
