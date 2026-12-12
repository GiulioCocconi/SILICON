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

// Controls whether bus interpretations (extensions, comparisons, arithmetic)
// treat the most-significant logical bit as a two's-complement sign bit.
enum class Signedness : bool { UNSIGNED = false, SIGNED = true };

// Arbitrary-width ripple/block addition of two buses with carry-out extension.
[[nodiscard]] BusValue operator+(const BusValue& a, const BusValue& b);

// Computes the two's complement negation (-n = ~n + 1) across multi-state logic.
[[nodiscard]] BusValue twosComplement(const BusValue& n);

// Compares two buses under three-valued interval semantics.
// Returns std::partial_ordering::unordered when unknown/floating bits make relative order
// ambiguous.
[[nodiscard]] std::partial_ordering compare(const BusValue& lhs, const BusValue& rhs,
                                            Signedness signedness = Signedness::UNSIGNED);

// Shifts the bus left (amount < 0) or right (amount > 0).
// For right shifts, sign-extends if signedness is SIGNED; otherwise zero-fills.
[[nodiscard]] BusValue shift(const BusValue& v, ptrdiff_t amount,
                             Signedness signedness = Signedness::UNSIGNED);

// Multi-state multiplication supporting arbitrary widths and Kleene uncertainty
// propagation.
[[nodiscard]] BusValue multiply(const BusValue& a, const BusValue& b,
                                Signedness signedness = Signedness::UNSIGNED);

// Integer division producing {Quotient, Remainder}.
[[nodiscard]] std::pair<BusValue, BusValue>
divide(const BusValue& a, const BusValue& b,
       Signedness signedness = Signedness::UNSIGNED);

}  // namespace SILICON::core
