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
#include <span>
#include <type_traits>
#include <utility>

#include <core/packedBits.hpp>

namespace SILICON::core::detail {

// Represents a 64-bit slice across all three orthogonal bit-planes.
// This structure implements bit-parallel (SWAR) evaluation of 4-state / 9-state
// digital logic (IEEE 1164 / Verilog semantics), allowing 64 logic gates
// to be simulated simultaneously in a single host CPU instruction cycle.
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

  // --- State Classification Masks (1 bit per simulation wire) ---

  // In digital gate simulation, high-impedance (Z, floating) inputs cannot
  // establish a valid voltage level and are treated by gates as indeterminate (X).
  // Thus, "unknowns" covers both floating nodes and true unknown states:
  //   UNKNOWN (0b110): nonBinary=1, special=1, value=0 -> (1 ^ 0) = 1
  //   HIGH_Z  (0b101): nonBinary=1, special=0, value=1 -> (0 ^ 1) = 1
  [[nodiscard]] constexpr Word unknowns() const noexcept
  {
    return nonBinary & (special ^ value);
  }

  // Floating tri-state wires (Z: 0b101).
  [[nodiscard]] constexpr Word highImpedance() const noexcept
  {
    return nonBinary & ~special & value;
  }

  // Structural faults or electrical contention (E: 0b100).
  [[nodiscard]] constexpr Word errors() const noexcept
  {
    return nonBinary & ~special & ~value;
  }

  // Deterministic boolean logic 0 (LOW: 0b000).
  [[nodiscard]] constexpr Word lows() const noexcept { return ~(nonBinary | value); }

  // Deterministic boolean logic 1 (HIGH: 0b001).
  [[nodiscard]] constexpr Word highs() const noexcept { return value & ~nonBinary; }

  // --- Multi-Valued Gate Logic ---

  // Kleene / IEEE 1164 multi-valued AND truth table:
  // 1. Structural ERROR (E) is sticky and propagates through gates.
  // 2. Logic 0 (LOW) is dominant: 0 AND X = 0 (an unknown input cannot change the 0
  // output).
  // 3. Output is UNKNOWN (X) if either input is unknown, unless overridden by a dominant
  // 0.
  // 4. Output is HIGH (1) if and only if both inputs are valid 1s.
  [[nodiscard]] constexpr LogicWord operator&(const LogicWord other) const noexcept
  {
    const auto error = errors() | other.errors();
    const auto unknown =
        (unknowns() | other.unknowns()) & ~(error | lows() | other.lows());
    const auto high = highs() & other.highs() & ~error;

    // Pack results into the 3-plane encoding:
    //   LOW   (000): nonBinary=0, special=0, value=0
    //   HIGH  (001): nonBinary=0, special=0, value=1
    //   UNK   (110): nonBinary=1, special=1, value=0
    //   ERROR (100): nonBinary=1, special=0, value=0
    return {error | unknown, unknown, high};
  }

  // Kleene / IEEE 1164 multi-valued OR truth table:
  // 1. Structural ERROR (E) is sticky.
  // 2. Logic 1 (HIGH) is dominant: 1 OR X = 1 (an unknown input cannot change the 1
  // output).
  // 3. Output is UNKNOWN (X) if either input is unknown, unless overridden by a
  // dominant 1.
  [[nodiscard]] constexpr LogicWord operator|(const LogicWord other) const noexcept
  {
    const auto error   = errors() | other.errors();
    const auto high    = (highs() | other.highs()) & ~error;
    const auto unknown = (unknowns() | other.unknowns()) & ~(error | high);

    return {error | unknown, unknown, high};
  }

  // Kleene / IEEE 1164 multi-valued XOR truth table:
  // Neither 0 nor 1 is dominant in XOR; any unknown or floating input
  // renders the output indeterminate (X), unless suppressed by an ERROR.
  [[nodiscard]] constexpr LogicWord operator^(const LogicWord other) const noexcept
  {
    const auto error   = errors() | other.errors();
    const auto unknown = (unknowns() | other.unknowns()) & ~error;
    const auto high    = (value ^ other.value) & ~(nonBinary | other.nonBinary);

    return {error | unknown, unknown, high};
  }

  // Inverts boolean states (0 -> 1, 1 -> 0) while preserving meta-states:
  // NOT(X) = X, NOT(Z) = X, and NOT(E) = E.
  [[nodiscard]] constexpr LogicWord inverted() const noexcept
  {
    const auto unknown = unknowns();
    // The previous lows become the new highs; errors and unknowns are preserved.
    return {errors() | unknown, unknown, lows()};
  }

  // Filters wires by masking with a uniform broadcasted state pattern across all planes.
  [[nodiscard]] constexpr LogicWord masked(const State state) const noexcept
  {
    return *this & fromState(state);
  }

  [[nodiscard]] constexpr bool operator==(const LogicWord&) const noexcept = default;
};

// Non-owning Structure-of-Arrays (SoA) view over the three storage planes of a logical
// vector. SoA layout enables SIMD/SWAR processing across contiguous 64-bit blocks of
// identical planes.
template <bool IsConst> struct LogicPlanesView {
  using PlaneWord = std::conditional_t<IsConst, const Word, Word>;

  std::span<PlaneWord> nonBinary;
  std::span<PlaneWord> special;
  std::span<PlaneWord> value;

  constexpr LogicPlanesView() noexcept = default;

  constexpr LogicPlanesView(std::span<PlaneWord> nb, std::span<PlaneWord> sp,
                            std::span<PlaneWord> val) noexcept
    : nonBinary(nb), special(sp), value(val)
  {
  }

  // Allows implicit conversion from a mutable view (IsConst == false) to a const view
  // (IsConst == true).
  constexpr LogicPlanesView(const LogicPlanesView<false>& other) noexcept
    requires(IsConst)
    : nonBinary(other.nonBinary), special(other.special), value(other.value)
  {
  }

  // Total number of 64-bit words per plane.
  [[nodiscard]] constexpr std::size_t size() const noexcept { return nonBinary.size(); }

  // Access a specific plane buffer by plane identifier.
  [[nodiscard]] constexpr std::span<PlaneWord>
  operator[](const Plane plane) const noexcept
  {
    switch (plane) {
      case Plane::nonBinary: return nonBinary;
      case Plane::special: return special;
      case Plane::value: return value;
    }
    std::unreachable();
  }

  // Reassembles 64 parallel logic states at word slice `index`.
  [[nodiscard]] constexpr LogicWord operator[](const std::size_t index) const noexcept
  {
    return {nonBinary[index], special[index], value[index]};
  }

  // Writes back a 64-wire simulation result across the three planes.
  constexpr void set(const std::size_t index, const LogicWord word) const noexcept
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
