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

/** @brief Evaluates up to wordBits independent gates across two encoding planes. */
struct LogicWord {
  Word nonBinary;  ///< Set for X and Z.
  Word value;      ///< Set for HIGH and X.

  /** @brief Broadcasts a scalar state to every lane. */
  [[nodiscard]] static constexpr LogicWord fromState(const State state) noexcept
  {
    return {stateFill(state, Plane::nonBinary), stateFill(state, Plane::value)};
  }

  /**
   * @brief Reconstructs one lane's stored State encoding.
   * @pre bit < wordBits.
   */
  [[nodiscard]] constexpr State stateAt(const std::size_t bit) const noexcept
  {
    return decodeState(nonBinary, value, bit);
  }

  /** @brief Masks lanes containing high impedance (Z). */
  [[nodiscard]] constexpr Word highImpedance() const noexcept
  {
    return nonBinary & ~value;
  }

  /** @brief Masks binary HIGH lanes. */
  [[nodiscard]] constexpr Word highs() const noexcept { return value & ~nonBinary; }

  [[nodiscard]] constexpr LogicWord operator&(const LogicWord other) const noexcept
  {
    // A lane can be high if both inputs can be high.
    const auto mayBeHigh = (value | nonBinary) & (other.value | other.nonBinary);
    return {mayBeHigh & (nonBinary | other.nonBinary), mayBeHigh};
  }

  [[nodiscard]] constexpr LogicWord operator|(const LogicWord other) const noexcept
  {
    const auto high    = highs() | other.highs();
    const auto unknown = (nonBinary | other.nonBinary) & ~high;
    return {unknown, high | unknown};
  }

  [[nodiscard]] constexpr LogicWord operator^(const LogicWord other) const noexcept
  {
    const auto unknown = nonBinary | other.nonBinary;
    return {unknown, unknown | (value ^ other.value)};
  }

  /** @brief Inverts binary lanes and maps both X and Z to X. */
  [[nodiscard]] constexpr LogicWord inverted() const noexcept
  {
    return {nonBinary, nonBinary | ~value};
  }

  [[nodiscard]] constexpr bool operator==(const LogicWord&) const noexcept = default;
};

/**
 * @brief Non-owning view of the two active storage planes.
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
   * @brief Borrows the two plane buffers without copying their words.
   * @pre Both spans have the same size.
   */
  constexpr LogicPlanesView(std::span<PlaneWord> nb, std::span<PlaneWord> val) noexcept
    : buffers{nb, val}
  {
  }

  template <bool OtherConst>
    requires(IsConst && !OtherConst)
  constexpr LogicPlanesView(const LogicPlanesView<OtherConst>& other) noexcept
    : buffers{other[Plane::nonBinary], other[Plane::value]}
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
    return {(*this)[Plane::nonBinary][index], (*this)[Plane::value][index]};
  }

  /**
   * @brief Writes a parallel result across the two planes.
   * @pre index < size().
   */
  constexpr void set(const std::size_t index, const LogicWord word) const noexcept
    requires(!IsConst)
  {
    (*this)[Plane::nonBinary][index] = word.nonBinary;
    (*this)[Plane::value][index]     = word.value;
  }
};

using LogicPlanes      = LogicPlanesView<false>;
using ConstLogicPlanes = LogicPlanesView<true>;

}  // namespace SILICON::core::detail
