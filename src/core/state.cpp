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

#include <core/logicWord.hpp>
#include <core/state.hpp>

namespace SILICON::core {
namespace {
  // Generate scalar tables from the packed logic at compile time, so scalar
  // operators share its semantics without paying for word conversions at runtime.
  constexpr std::size_t encodingCount = std::size_t{1} << detail::planeCount;

  constexpr auto binaryTable(const auto operation)
  {
    std::array<std::array<State, encodingCount>, encodingCount> table{};
    for (std::size_t a = 0; a < encodingCount; ++a)
      for (std::size_t b = 0; b < encodingCount; ++b)
        table[a][b] = operation(detail::LogicWord::fromState(static_cast<State>(a)),
                                detail::LogicWord::fromState(static_cast<State>(b)))
                          .stateAt(0);
    return table;
  }

  constexpr auto andTable = binaryTable([](auto a, auto b) { return a & b; });
  constexpr auto orTable  = binaryTable([](auto a, auto b) { return a | b; });
  constexpr auto xorTable = binaryTable([](auto a, auto b) { return a ^ b; });
  constexpr auto notTable = [] {
    std::array<State, encodingCount> table{};
    for (std::size_t a = 0; a < encodingCount; ++a)
      table[a] =
          detail::LogicWord::fromState(static_cast<State>(a)).inverted().stateAt(0);
    return table;
  }();
}  // namespace

State operator&&(const State& a, const State& b)
{
  return andTable[std::to_underlying(a)][std::to_underlying(b)];
}

State operator||(const State& a, const State& b)
{
  return orTable[std::to_underlying(a)][std::to_underlying(b)];
}

State operator!(const State& a)
{
  return notTable[std::to_underlying(a)];
}

State operator^(const State& a, const State& b)
{
  return xorTable[std::to_underlying(a)][std::to_underlying(b)];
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
