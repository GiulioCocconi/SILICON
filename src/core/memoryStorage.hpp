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

#include <cstddef>
#include <stdexcept>
#include <utility>

#include <core/busValue.hpp>

namespace SILICON::core {

/**
 * @brief Fixed-geometry cells packed consecutively across two bitplanes.
 *
 * BusValue owns the single contiguous allocation and implements packed range
 * transfers. Cells have no objects, allocations or alignment padding of their
 * own. Both State encoding bits round-trip, including Z; this storage assigns no
 * logic semantics to them.
 */
class MemoryStorage {
  BusValue    data;
  std::size_t width = 0;
  std::size_t depth = 0;

  static std::size_t bitCount(const std::size_t wordWidth, const std::size_t words)
  {
    if (wordWidth == 0 || words == 0)
      throw std::invalid_argument("MemoryStorage geometry must be nonzero");

    if (words > BusValue::max_size() / wordWidth)
      throw std::length_error("MemoryStorage geometry exceeds packed storage limit");

    return wordWidth * words;
  }

  [[nodiscard]] std::size_t offset(const std::size_t address) const
  {
    if (address >= depth)
      throw std::out_of_range("MemoryStorage address out of range");

    return address * width;
  }

public:
  MemoryStorage() = default;
  /**
   * @brief Creates @p words cells of @p wordWidth states, initialized to @p fill.
   * @throws std::invalid_argument If either dimension is zero.
   * @throws std::length_error If the total width exceeds BusValue::max_size().
   */
  MemoryStorage(const std::size_t wordWidth, const std::size_t words,
                const State fill = State::UNKNOWN)
    : data(bitCount(wordWidth, words), fill), width(wordWidth), depth(words)
  {
  }

  // Keep moved-from geometry consistent with the empty BusValue.
  MemoryStorage(const MemoryStorage&)            = default;
  MemoryStorage& operator=(const MemoryStorage&) = default;

  MemoryStorage(MemoryStorage&& other) noexcept
    : data(std::move(other.data)),
      width(std::exchange(other.width, 0)),
      depth(std::exchange(other.depth, 0))
  {
  }

  MemoryStorage& operator=(MemoryStorage&& other) noexcept
  {
    if (this != &other) {
      data  = std::move(other.data);
      width = std::exchange(other.width, 0);
      depth = std::exchange(other.depth, 0);
    }
    return *this;
  }

  [[nodiscard]] bool            empty() const noexcept { return depth == 0; }
  [[nodiscard]] std::size_t     size() const noexcept { return depth; }
  [[nodiscard]] std::size_t     wordWidth() const noexcept { return width; }
  [[nodiscard]] const BusValue& bits() const noexcept { return data; }

  /**
   * @brief Extracts an independent value containing the addressed cell.
   * @throws std::out_of_range If @p address is outside the memory.
   */
  [[nodiscard]] BusValue read(const std::size_t address) const
  {
    return data.slice(offset(address), width);
  }

  /**
   * @brief Replaces one cell without modifying adjacent cells or allocating.
   * @throws std::out_of_range If @p address is outside the memory.
   * @throws std::invalid_argument If value.size() differs from wordWidth().
   */
  void write(const std::size_t address, const BusValue& value)
  {
    const auto start = offset(address);

    if (value.size() != width)
      throw std::invalid_argument("MemoryStorage word widths must match");

    data.replace(start, value);
  }
};

}  // namespace SILICON::core
