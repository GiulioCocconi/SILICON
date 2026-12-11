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
  Word      unknowns() const noexcept { return nonBinary & (special ^ value); }
  Word      highImpedance() const noexcept { return nonBinary & ~special & value; }
  Word      errors() const noexcept { return nonBinary & ~special & ~value; }
  Word      lows() const noexcept { return ~(nonBinary | value); }
  Word      highs() const noexcept { return value & ~nonBinary; }
  LogicWord operator&(LogicWord other) const noexcept
  {
    const auto error = errors() | other.errors();
    const auto unknown =
        (unknowns() | other.unknowns()) & ~(error | lows() | other.lows());
    return {error | unknown, unknown, highs() & other.highs() & ~error};
  }
  LogicWord operator|(LogicWord other) const noexcept
  {
    const auto error   = errors() | other.errors();
    const auto high    = (highs() | other.highs()) & ~error;
    const auto unknown = (unknowns() | other.unknowns()) & ~(error | high);
    return {error | unknown, unknown, high};
  }
  LogicWord operator^(LogicWord other) const noexcept
  {
    const auto error   = errors() | other.errors();
    const auto unknown = (unknowns() | other.unknowns()) & ~error;
    const auto high    = (value ^ other.value) & ~(nonBinary | other.nonBinary);
    return {error | unknown, unknown, high};
  }
  LogicWord masked(State state) const noexcept
  {
    const auto fill = [state](Plane plane) { return stateFill(state, plane); };
    return *this
           & LogicWord{fill(Plane::nonBinary), fill(Plane::special), fill(Plane::value)};
  }
  LogicWord inverted() const noexcept
  {
    const auto unknown = unknowns();
    return {errors() | unknown, unknown, lows()};
  }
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
