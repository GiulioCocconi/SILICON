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

#include <compare>
#include <cstddef>
#include <utility>

#include <core/busValue.hpp>

namespace SILICON::core {

/**
 * @brief Adds zero-extended operands using gate semantics for nonbinary states.
 * @return A value of width max(a.size(), b.size()) + 1, including carry-out.
 */
[[nodiscard]] BusValue operator+(const BusValue& a, const BusValue& b);

/**
 * @brief Computes two's complement negation (~n + 1) using gate semantics.
 * @return A value with the same width as @p n; carry-out is discarded.
 */
[[nodiscard]] BusValue twosComplement(const BusValue& n);

/**
 * @brief Compares possible numeric values of X/Z bits using interval endpoints.
 * @return Unordered for empty operands, E bits, or overlapping uncertain
 * intervals; otherwise the numerical ordering under @p signedness.
 * @note Evaluates endpoints without allocating temporary values.
 */
[[nodiscard]] std::partial_ordering compare(const BusValue& lhs, const BusValue& rhs,
                                            Signedness signedness = Signedness::UNSIGNED);

/**
 * @brief Shifts left for negative @p amount and right for positive @p amount.
 *
 * Left shifts zero-fill. Right shifts repeat the most-significant state when
 * @p signedness is Signedness::SIGNED, including X/Z/E; otherwise they zero-fill.
 * @return A value with the same width as @p v, even for oversized shifts.
 */
[[nodiscard]] BusValue shift(const BusValue& v, ptrdiff_t amount,
                             Signedness signedness = Signedness::UNSIGNED);

/**
 * @brief Multiplies operands using gate semantics for nonbinary inputs.
 * @return A product of width a.size() + b.size().
 * @throws std::invalid_argument If either operand is empty.
 * @throws std::length_error If the product width exceeds BusValue::max_size().
 */
[[nodiscard]] BusValue multiply(const BusValue& a, const BusValue& b,
                                Signedness signedness = Signedness::UNSIGNED);

/**
 * @brief Divides integer values, truncating the quotient toward zero.
 *
 * E in either operand fills both results with E; otherwise X/Z fills them with X.
 * @return {quotient, remainder}, with widths a.size() and b.size(), respectively.
 * @throws std::invalid_argument If either operand is empty or @p b is all LOW.
 */
[[nodiscard]] std::pair<BusValue, BusValue>
divide(const BusValue& a, const BusValue& b,
       Signedness signedness = Signedness::UNSIGNED);

}  // namespace SILICON::core
