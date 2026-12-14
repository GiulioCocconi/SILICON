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

#include <core/busValueNumeric.hpp>

#include <boost/multiprecision/cpp_int/import_export.hpp>
#include <stdexcept>

namespace SILICON::core {

BusValue busValueFromInteger(const BigInt& value, const std::size_t width)
{
  BusValue result(width, State::LOW);
  if (width == 0)
    return result;

  const BigInt bitPattern = value & ((BigInt{1} << width) - 1);
  const auto   words      = detail::BusValueAccess::planes(result)[detail::Plane::value];
  boost::multiprecision::export_bits(bitPattern, words.data(), detail::wordBits, false);
  return result;
}

BigInt integerFromBusValue(const BusValue& value, const Signedness signedness)
{
  if (value.empty())
    return 0;

  if (!value.isBinary())
    throw std::invalid_argument("Bus values must contain only 0 or 1 to form an integer");

  const auto words = detail::BusValueAccess::planes(value)[detail::Plane::value];
  BigInt     result;
  boost::multiprecision::import_bits(result, words.data(), words.data() + words.size(),
                                     detail::wordBits, false);

  if (signedness == Signedness::SIGNED && value.back() == State::HIGH)
    result -= BigInt{1} << value.size();

  return result;
}

}  // namespace SILICON::core
