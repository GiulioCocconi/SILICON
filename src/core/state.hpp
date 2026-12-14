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
#include <stdexcept>
#include <string>
#include <utility>

namespace SILICON::core {

namespace detail {
  enum class Plane : std::size_t { nonBinary, special, value };

  inline constexpr std::array  planes{Plane::nonBinary, Plane::special, Plane::value};
  inline constexpr std::size_t planeCount = planes.size();

  constexpr unsigned planeMask(const Plane plane) noexcept
  {
    // Storage orders planes from the most significant encoding bit to the least.
    return 1u << (planeCount - 1 - std::to_underlying(plane));
  }
}  // namespace detail

/**
 * @brief Three-bit logic encoding. Bit 2 marks non-binary states.
 *
 * UNKNOWN may be HIGH or LOW, so HIGH || UNKNOWN == HIGH. ERROR is reserved
 * for structural and simulation failures. Gates treat Z as X; driver resolution
 * treats Z as neutral and conflicting binary drivers as X. Encoding bits classify
 * states; logic operators retain their own state-specific semantics.
 */
enum class State : unsigned char {
  LOW            = 0b000,
  HIGH           = 0b001,
  UNKNOWN        = 0b110,
  ERROR          = 0b100,
  HIGH_IMPEDANCE = 0b101,
};

State operator&&(const State& a, const State& b);
State operator||(const State& a, const State& b);
State operator^(const State& a, const State& b);
State operator!(const State& a);

std::string to_str(State s);

/** @brief Converts a supported state to its raw text representation. */
[[nodiscard]] constexpr char stateToChar(const State state)
{
  switch (state) {
    case State::LOW: return '0';
    case State::HIGH: return '1';
    case State::UNKNOWN: return 'X';
    case State::ERROR: return 'E';
    case State::HIGH_IMPEDANCE: return 'Z';
  }
  throw std::invalid_argument("Invalid logic state");
}

/** @brief Parses a raw state character, accepting either letter case. */
[[nodiscard]] constexpr State stateFromChar(const char character)
{
  switch (character) {
    case '0': return State::LOW;
    case '1': return State::HIGH;
    case 'x':
    case 'X': return State::UNKNOWN;
    case 'z':
    case 'Z': return State::HIGH_IMPEDANCE;
    case 'e':
    case 'E': return State::ERROR;
    default: throw std::invalid_argument("Raw states must be 0, 1, X, Z, or E");
  }
}

}  // namespace SILICON::core

namespace SILICON::wireUtils {

/** @brief True when the encoding's non-binary bit is clear. */
[[nodiscard]] constexpr bool isKnownBinary(const core::State state)
{
  constexpr auto mask = core::detail::planeMask(core::detail::Plane::nonBinary);
  return (std::to_underlying(state) & mask) == 0;
}

}  // namespace SILICON::wireUtils
