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

/**
 * @brief Evaluates up to wordBits independent gates across three encoding planes.
 *
 * For the five defined states, E propagates through gates. Otherwise LOW controls
 * AND, HIGH controls OR, and X/Z produce X when no controlling input determines
 * the result. Driver resolution has separate semantics.
 */
struct LogicWord {
  Word nonBinary;  ///< Encoding bit 2: set for X, Z, and E.
  Word special;    ///< Encoding bit 1: distinguishes nonbinary states.
  Word value;      ///< Encoding bit 0: the truth value for binary states.

  /** @brief Broadcasts a scalar state to every lane. */
  [[nodiscard]] static constexpr LogicWord fromState(const State state) noexcept
  {
    return {stateFill(state, Plane::nonBinary), stateFill(state, Plane::special),
            stateFill(state, Plane::value)};
  }

  /**
   * @brief Reconstructs one lane's stored State encoding.
   * @pre bit < wordBits.
   */
  [[nodiscard]] constexpr State stateAt(const std::size_t bit) const noexcept
  {
    return decodeState(nonBinary, special, value, bit);
  }

  /** @brief Masks X/Z lanes, which gates treat as indeterminate; excludes E. */
  [[nodiscard]] constexpr Word unknownOrFloating() const noexcept
  {
    return nonBinary & (special ^ value);
  }

  /** @brief Masks lanes containing high impedance (Z). */
  [[nodiscard]] constexpr Word highImpedance() const noexcept
  {
    return nonBinary & ~special & value;
  }

  /** @brief Masks lanes containing explicit simulation or structural errors (E). */
  [[nodiscard]] constexpr Word errors() const noexcept
  {
    return nonBinary & ~special & ~value;
  }

  /** @brief Masks binary LOW lanes. */
  [[nodiscard]] constexpr Word lows() const noexcept { return ~(nonBinary | value); }

  /** @brief Masks binary HIGH lanes. */
  [[nodiscard]] constexpr Word highs() const noexcept { return value & ~nonBinary; }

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

  /** @brief Inverts binary lanes; NOT(X) = X, NOT(Z) = X, and NOT(E) = E. */
  [[nodiscard]] constexpr LogicWord inverted() const noexcept
  {
    const auto unknown = unknownOrFloating();
    // The previous lows become the new highs; errors and unknowns are preserved.
    return {errors() | unknown, unknown, lows()};
  }

  [[nodiscard]] constexpr bool operator==(const LogicWord&) const noexcept = default;
};

/**
 * @brief Non-owning view of the three active storage planes.
 * @tparam IsConst Whether the underlying words are read-only, as with std::span.
 * @note The view does not extend the lifetime of the underlying storage.
 */
template <bool IsConst> struct LogicPlanesView {
  using PlaneWord = std::conditional_t<IsConst, const Word, Word>;

private:
  std::array<std::span<PlaneWord>, planeCount> buffers;

public:
  constexpr LogicPlanesView() noexcept = default;

  /**
   * @brief Borrows the three plane buffers without copying their words.
   * @pre All three spans have the same size.
   */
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

  /** @brief Returns the number of active words per plane. */
  [[nodiscard]] constexpr std::size_t size() const noexcept { return buffers[0].size(); }

  /** @brief Borrows one plane's active words. */
  [[nodiscard]] constexpr std::span<PlaneWord>
  operator[](const Plane plane) const noexcept
  {
    return buffers[std::to_underlying(plane)];
  }

  /**
   * @brief Reconstructs the parallel states at word @p index.
   * @pre index < size().
   */
  [[nodiscard]] constexpr LogicWord operator[](const std::size_t index) const noexcept
  {
    return {(*this)[Plane::nonBinary][index], (*this)[Plane::special][index],
            (*this)[Plane::value][index]};
  }

  /**
   * @brief Writes a parallel result across the three planes.
   * @pre index < size().
   */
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
