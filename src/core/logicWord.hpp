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

#include <array>
#include <cstddef>
#include <span>
#include <type_traits>
#include <utility>

#include <core/packedBits.hpp>

namespace SILICON::core::detail {

// Evaluates up to wordBits independent gates across three encoding planes.
struct LogicWord {
  Word nonBinary;  // Bit 2: 1 if non-binary (X, Z, E), 0 if binary (0, 1)
  Word special;    // Bit 1: Disambiguates non-binary states (X vs Z vs E)
  Word value;      // Bit 0: Binary truth value (1 for HIGH, 0 for LOW)

  // Broadcasts a scalar state to every lane for shared scalar/packed evaluation.
  [[nodiscard]] static constexpr LogicWord fromState(const State state) noexcept
  {
    return {stateFill(state, Plane::nonBinary), stateFill(state, Plane::special),
            stateFill(state, Plane::value)};
  }

  [[nodiscard]] constexpr State stateAt(const std::size_t bit) const noexcept
  {
    return decodeState(nonBinary, special, value, bit);
  }

  // Gate inputs X and Z are both indeterminate; storage still distinguishes them.
  [[nodiscard]] constexpr Word unknownOrFloating() const noexcept
  {
    return nonBinary & (special ^ value);
  }

  // Floating tri-state wires (Z: 0b101).
  [[nodiscard]] constexpr Word highImpedance() const noexcept
  {
    return nonBinary & ~special & value;
  }

  // Explicit simulation or structural errors (E: 0b100).
  [[nodiscard]] constexpr Word errors() const noexcept
  {
    return nonBinary & ~special & ~value;
  }

  // Deterministic boolean logic 0 (LOW: 0b000).
  [[nodiscard]] constexpr Word lows() const noexcept { return ~(nonBinary | value); }

  // Deterministic boolean logic 1 (HIGH: 0b001).
  [[nodiscard]] constexpr Word highs() const noexcept { return value & ~nonBinary; }

  // E propagates through gates. Otherwise LOW controls AND, HIGH controls OR,
  // and X/Z produce X when no controlling input determines the result.
  [[nodiscard]] constexpr LogicWord operator&(const LogicWord other) const noexcept
  {
    const auto error   = errors() | other.errors();
    const auto unknown = (unknownOrFloating() | other.unknownOrFloating())
                         & ~(error | lows() | other.lows());
    const auto high = highs() & other.highs() & ~error;

    return {error | unknown, unknown, high};
  }

  [[nodiscard]] constexpr LogicWord operator|(const LogicWord other) const noexcept
  {
    const auto error = errors() | other.errors();
    const auto high  = (highs() | other.highs()) & ~error;
    const auto unknown =
        (unknownOrFloating() | other.unknownOrFloating()) & ~(error | high);

    return {error | unknown, unknown, high};
  }

  [[nodiscard]] constexpr LogicWord operator^(const LogicWord other) const noexcept
  {
    const auto error   = errors() | other.errors();
    const auto unknown = (unknownOrFloating() | other.unknownOrFloating()) & ~error;
    const auto high    = (value ^ other.value) & ~(nonBinary | other.nonBinary);

    return {error | unknown, unknown, high};
  }

  // NOT(X) = X, NOT(Z) = X, and NOT(E) = E.
  [[nodiscard]] constexpr LogicWord inverted() const noexcept
  {
    const auto unknown = unknownOrFloating();
    // The previous lows become the new highs; errors and unknowns are preserved.
    return {errors() | unknown, unknown, lows()};
  }

  [[nodiscard]] constexpr bool operator==(const LogicWord&) const noexcept = default;
};

// Non-owning active-word view. Constness applies to the words, like std::span.
template <bool IsConst> struct LogicPlanesView {
  using PlaneWord = std::conditional_t<IsConst, const Word, Word>;

private:
  std::array<std::span<PlaneWord>, planeCount> buffers;

public:
  constexpr LogicPlanesView() noexcept = default;

  constexpr LogicPlanesView(std::span<PlaneWord> nb, std::span<PlaneWord> sp,
                            std::span<PlaneWord> val) noexcept
    : buffers{nb, sp, val}
  {
  }

  template <bool OtherConst>
    requires(IsConst && !OtherConst)
  constexpr LogicPlanesView(const LogicPlanesView<OtherConst>& other) noexcept
    : buffers{other[Plane::nonBinary], other[Plane::special], other[Plane::value]}
  {
  }

  // Total number of 64-bit words per plane.
  [[nodiscard]] constexpr std::size_t size() const noexcept { return buffers[0].size(); }

  // Access a specific plane buffer by plane identifier.
  [[nodiscard]] constexpr std::span<PlaneWord>
  operator[](const Plane plane) const noexcept
  {
    return buffers[std::to_underlying(plane)];
  }

  // Reassembles 64 parallel logic states at word slice `index`.
  [[nodiscard]] constexpr LogicWord operator[](const std::size_t index) const noexcept
  {
    return {(*this)[Plane::nonBinary][index], (*this)[Plane::special][index],
            (*this)[Plane::value][index]};
  }

  // Writes back a 64-wire simulation result across the three planes.
  constexpr void set(const std::size_t index, const LogicWord word) const noexcept
    requires(!IsConst)
  {
    (*this)[Plane::nonBinary][index] = word.nonBinary;
    (*this)[Plane::special][index]   = word.special;
    (*this)[Plane::value][index]     = word.value;
  }
};

using LogicPlanes      = LogicPlanesView<false>;
using ConstLogicPlanes = LogicPlanesView<true>;

}  // namespace SILICON::core::detail
