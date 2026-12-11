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
#include <core/packedBits.hpp>
#include <cstddef>
#include <span>
#include <type_traits>
namespace SILICON::core::detail {
// Parallel encoding words; storage preserves all reserved encodings.
struct LogicWord {
  Word      nonBinary, special, value;
  Word      unknowns() const noexcept { return nonBinary & special & ~value; }
  Word      errors() const noexcept { return nonBinary & ~special & ~value; }
  Word      logicalErrors() const noexcept { return nonBinary & ~special; }
  Word      lows() const noexcept { return ~(nonBinary | value); }
  LogicWord operator&(LogicWord other) const noexcept
  {
    const auto errors   = logicalErrors() | other.logicalErrors();
    const auto unknowns = (special | other.special) & ~(errors | lows() | other.lows());
    return {errors | unknowns, unknowns, value & other.value};
  }
  LogicWord operator|(LogicWord other) const noexcept
  {
    const auto errors   = logicalErrors() | other.logicalErrors();
    const auto highs    = (value | other.value) & ~errors;
    const auto unknowns = (special | other.special) & ~(errors | highs);
    return {errors | unknowns, unknowns, highs};
  }
  LogicWord operator^(LogicWord other) const noexcept
  {
    const auto errors   = logicalErrors() | other.logicalErrors();
    const auto unknowns = (special | other.special) & ~errors;
    const auto highs    = (value ^ other.value) & ~(nonBinary | other.nonBinary);
    return {errors | unknowns, unknowns, highs};
  }
  LogicWord masked(State state) const noexcept
  {
    const auto errors   = (state == State::ERROR ? allBits : 0) | logicalErrors();
    const auto unknowns = state == State::UNKNOWN ? (special | value) & ~errors : 0;
    return {errors | unknowns, unknowns, 0};
  }
  LogicWord inverted() const noexcept { return {nonBinary, special, lows()}; }
};

// Non-owning view over the three packed planes of one logical value.
template <bool IsConst> struct LogicPlanesView {
  using PlaneWord = std::conditional_t<IsConst, const Word, Word>;

  std::span<PlaneWord> nonBinary;
  std::span<PlaneWord> special;
  std::span<PlaneWord> value;

  [[nodiscard]] std::size_t          size() const noexcept { return nonBinary.size(); }
  [[nodiscard]] std::span<PlaneWord> operator[](const Plane plane) const noexcept
  {
    switch (plane) {
      case Plane::nonBinary: return nonBinary;
      case Plane::special: return special;
      case Plane::value: return value;
    }
    return {};
  }
  [[nodiscard]] LogicWord operator[](const std::size_t index) const noexcept
  {
    return {nonBinary[index], special[index], value[index]};
  }
  void set(const std::size_t index, const LogicWord word) noexcept
    requires(!IsConst)
  {
    nonBinary[index] = word.nonBinary;
    special[index]   = word.special;
    value[index]     = word.value;
  }
};

using LogicPlanes      = LogicPlanesView<false>;
using ConstLogicPlanes = LogicPlanesView<true>;
}  // namespace SILICON::core::detail
