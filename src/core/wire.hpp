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
#include <atomic>
#include <compare>
#include <cstdint>
#include <format>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <vector>

#include <core/busValueArithmetic.hpp>

namespace SILICON::core {

class Component;
using Component_weakPtr = std::weak_ptr<Component>;
using Component_ptr     = std::shared_ptr<Component>;
using Component_set     = std::set<Component_ptr, std::owner_less<Component_ptr>>;

class Wire {
private:
  static inline std::atomic<uint64_t> nextId{0};

  /** @brief State shared between the simulation worker and UI readers. */
  std::atomic<State> currentState;
  struct Driver {
    State             state;
    Component_weakPtr source;
  };
  std::optional<Driver> firstDriver;
  std::vector<Driver>   additionalDrivers;

  void                updateDriver(State state, const Component_weakPtr& source);
  [[nodiscard]] State resolvedState() const;
  uint64_t            id;

public:
  Wire();
  explicit Wire(State s);
  Wire(uint64_t id, State s);

  /**
   * @brief Copies a wire while preserving its existing identifier and drivers.
   *
   * Explicitly defined because std::atomic is not implicitly copyable.
   * @param other Wire to copy
   */
  Wire(const Wire& other);

  /**
   * @brief Assigns state, drivers, and identifier from another wire.
   * @param other Wire to assign
   * @return This wire
   */
  Wire& operator=(const Wire& other);

  /**
   * @brief Reads the current state safely while simulation may update it.
   * @return Current logic state
   */
  [[nodiscard]] State    getCurrentState() const;
  [[nodiscard]] uint64_t getId() const { return id; }

  /** Administrative reset: clears all contributions and installs a seed value. */
  void forceSetCurrentState(State newState);

  /** Clears every contribution and resolves the undriven wire to Z. */
  void               clearDrivers();
  [[nodiscard]] bool hasDrivers() const { return firstDriver.has_value(); }
  [[nodiscard]] std::optional<State>
  getDriverState(const Component_weakPtr& source) const;

  struct DriverUpdate {
    State             state;
    Component_weakPtr source;
  };
  /** Updates contributions and publishes the resolved state once. */
  void applyDriverUpdates(std::span<const DriverUpdate> updates);

  /** Updates only this source's contribution, retaining other drivers. */
  void forceSetCurrentState(State newState, const Component_weakPtr& source);
  void setCurrentState(State newState, const Component_weakPtr& requestedBy);

  static void  safeSetCurrentState(const std::weak_ptr<Wire>& w, State newState,
                                   const Component_weakPtr& requestedBy);
  static State safeGetCurrentState(const std::weak_ptr<Wire>& w);
};

using Wire_ptr = std::shared_ptr<Wire>;

class Bus {
private:
  std::vector<Wire_ptr> busData;

public:
  Bus() = default;
  explicit Bus(unsigned short size);
  explicit Bus(std::vector<Wire_ptr> busData);
  Bus(std::initializer_list<Wire> initList);
  Bus(std::initializer_list<Wire_ptr> initList);

  void setSize(unsigned short size);

  bool forceSetCurrentValue(const BusValue& value);

  /**
   * @brief Updates only the specified source's bus contribution.
   * @param value The value to set
   * @param authorizedBy The source driving this value
   * @return Non-zero if value exceeds bus size (overflow), zero otherwise
   */
  [[nodiscard]] bool forceSetCurrentValue(const BusValue&          value,
                                          const Component_weakPtr& authorizedBy);
  [[nodiscard]] bool setCurrentValue(const BusValue&          value,
                                     const Component_weakPtr& requestedBy);

  [[nodiscard]] BusValue getCurrentValue() const;
  [[nodiscard]] bool     isInErrorState() const;
  [[nodiscard]] bool     hasUnknowns() const;
  [[nodiscard]] bool     hasHighImpedance() const;
  [[nodiscard]] bool     sharesWireWith(const Bus& other) const;

  const Wire_ptr& operator[](const unsigned short index) const
  {
    return this->busData.at(index);
  }

  Wire_ptr& operator[](const unsigned short index) { return this->busData.at(index); }

  explicit operator std::vector<Wire_ptr>() const { return this->busData; }
  explicit operator std::vector<Wire_ptr>() { return this->busData; }

  auto begin() { return this->busData.begin(); }
  auto end() { return this->busData.end(); }

  [[nodiscard]] auto begin() const { return this->busData.begin(); }
  [[nodiscard]] auto end() const { return this->busData.end(); }

  [[nodiscard]] auto size() { return this->busData.size(); }
  [[nodiscard]] auto size() const { return this->busData.size(); }

  bool                 operator==(const Bus& other) const;
  std::strong_ordering operator<=>(const Bus& other) const;
};

}  // namespace SILICON::core
