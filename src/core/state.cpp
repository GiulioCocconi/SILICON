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

#include <core/state.hpp>
namespace SILICON::core {
State operator&&(const State& a, const State& b)
{
  if (a == State::HIGH && b == State::HIGH)
    return State::HIGH;
  if (a == State::ERROR || b == State::ERROR)
    return State::ERROR;
  if (a == State::LOW || b == State::LOW)
    return State::LOW;
  return State::UNKNOWN;
}

State operator||(const State& a, const State& b)
{
  if (a == State::LOW && b == State::LOW)
    return State::LOW;
  if (a == State::ERROR || b == State::ERROR)
    return State::ERROR;
  if (a == State::HIGH || b == State::HIGH)
    return State::HIGH;
  return State::UNKNOWN;
}

State operator!(const State& a)
{
  if (a == State::ERROR)
    return State::ERROR;
  if (a == State::UNKNOWN || a == State::HIGH_IMPEDANCE)
    return State::UNKNOWN;
  if (a == State::LOW)
    return State::HIGH;
  return State::LOW;
}

State operator^(const State& a, const State& b)
{
  if (a == State::ERROR || b == State::ERROR)
    return State::ERROR;
  if (a == State::UNKNOWN || a == State::HIGH_IMPEDANCE || b == State::UNKNOWN
      || b == State::HIGH_IMPEDANCE)
    return State::UNKNOWN;
  if (a != b)
    return State::HIGH;
  return State::LOW;
}

std::string to_str(State s)
{
  switch (s) {
    case State::HIGH: return "HIGH";
    case State::LOW: return "LOW";
    case State::UNKNOWN: return "UNKNOWN";
    case State::ERROR: return "ERROR";
    case State::HIGH_IMPEDANCE: return "HIGH_IMPEDANCE";
  }
  throw std::logic_error("Unhandled State enum value");
}

}  // namespace SILICON::core
