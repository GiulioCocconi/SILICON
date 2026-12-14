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
  auto normalized = value.slice(0, std::min(value.size(), width));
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
  this->currentState = State::HIGH_IMPEDANCE;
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
    firstDriver(other.firstDriver),
    additionalDrivers(other.additionalDrivers),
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
  firstDriver       = other.firstDriver;
  additionalDrivers = other.additionalDrivers;
  id                = other.id;
  return *this;
}

State Wire::getCurrentState() const
{
  // State synchronization does not order other fields. Driver bookkeeping belongs
  // to the simulation thread; the UI only reads the published state.
  return this->currentState.load(std::memory_order_relaxed);
}

void Wire::forceSetCurrentState(const State newState)
{
  firstDriver.reset();
  additionalDrivers.clear();
  currentState.store(newState, std::memory_order_relaxed);
}

void Wire::clearDrivers()
{
  forceSetCurrentState(State::HIGH_IMPEDANCE);
}

namespace {
  bool sameSource(const Component_weakPtr& a, const Component_weakPtr& b)
  {
    return !a.owner_before(b) && !b.owner_before(a);
  }

  // Z releases a driver; conflicting active levels resolve to X, not E.
  State resolve(const State a, const State b)
  {
    if (a == State::ERROR || b == State::ERROR)
      return State::ERROR;
    if (a == State::HIGH_IMPEDANCE)
      return b;
    if (b == State::HIGH_IMPEDANCE || a == b)
      return a;
    return State::UNKNOWN;
  }
}  // namespace

std::optional<State> Wire::getDriverState(const Component_weakPtr& source) const
{
  if (firstDriver && sameSource(firstDriver->source, source))
    return firstDriver->state;
  for (const auto& driver : additionalDrivers)
    if (sameSource(driver.source, source))
      return driver.state;
  return std::nullopt;
}

void Wire::updateDriver(const State state, const Component_weakPtr& source)
{
  // An empty source denotes the anonymous external driver. Expired named
  // sources belong to retired topology and must not contend with replacement gates.
  const auto expired = [](const auto& driver) {
    return driver.source.expired() && !sameSource(driver.source, {});
  };
  if (firstDriver && expired(*firstDriver))
    firstDriver.reset();
  std::erase_if(additionalDrivers, expired);
  if (!firstDriver && !additionalDrivers.empty()) {
    firstDriver = std::move(additionalDrivers.back());
    additionalDrivers.pop_back();
  }
  if (source.expired() && !sameSource(source, {}))
    return;
  if (!firstDriver) {
    firstDriver.emplace(state, source);
    return;
  }
  if (sameSource(firstDriver->source, source)) {
    firstDriver->state = state;
    return;
  }
  for (auto& driver : additionalDrivers) {
    if (sameSource(driver.source, source)) {
      driver.state = state;
      return;
    }
  }
  additionalDrivers.emplace_back(state, source);
}

State Wire::resolvedState() const
{
  State state = firstDriver ? firstDriver->state : State::HIGH_IMPEDANCE;
  for (const auto& driver : additionalDrivers)
    state = resolve(state, driver.state);
  return state;
}

void Wire::applyDriverUpdates(const std::span<const DriverUpdate> updates)
{
  for (const auto& update : updates)
    updateDriver(update.state, update.source);
  currentState.store(resolvedState(), std::memory_order_relaxed);
}

void Wire::forceSetCurrentState(const State state, const Component_weakPtr& source)
{
  setCurrentState(state, source);
}

void Wire::setCurrentState(const State state, const Component_weakPtr& source)
{
  updateDriver(state, source);
  currentState.store(resolvedState(), std::memory_order_relaxed);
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

Bus::Bus(const unsigned short size)
{
  this->busData.reserve(size);
  for (unsigned short i = 0; i < size; i++)
    this->busData.push_back(std::make_shared<Wire>());
}

void Bus::setSize(const unsigned short size)
{
  const size_t oldSize = this->busData.size();
  this->busData.resize(size);
  for (size_t i = oldSize; i < size; i++)
    this->busData[i] = std::make_shared<Wire>();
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
    const auto state = Wire::safeGetCurrentState(el);
    return state == State::UNKNOWN || state == State::HIGH_IMPEDANCE;
  });
}

bool Bus::hasHighImpedance() const
{
  return std::ranges::any_of(busData, [](const auto& wire) {
    return Wire::safeGetCurrentState(wire) == State::HIGH_IMPEDANCE;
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
