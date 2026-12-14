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

#include <boost/multiprecision/cpp_int.hpp>
#include <core/busValue.hpp>
#include <cstddef>

namespace SILICON::core {

using BigInt = boost::multiprecision::cpp_int;

/**
 * @brief Builds an LSB-first BusValue from the low @p width bits of an integer.
 * Negative values use two's complement and sign extension; nonnegative values
 * use zero extension. Values are truncated to @p width bits; zero width is empty.
 */
[[nodiscard]] BusValue busValueFromInteger(const BigInt& value, std::size_t width);

/**
 * @brief Decodes an LSB-first BusValue as an arbitrary-precision integer.
 *
 * @p signedness controls interpretation of the most-significant bit.
 * @return The numerical value, or zero for an empty value.
 * @throws std::invalid_argument If any state is UNKNOWN, HIGH_IMPEDANCE, or ERROR.
 */
[[nodiscard]] BigInt integerFromBusValue(const BusValue& value,
                                         Signedness signedness = Signedness::UNSIGNED);

}  // namespace SILICON::core
