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
#include <gtest/gtest.h>

using namespace SILICON::core;

TEST(BusValueNumericHeaderTest, ConvertsWithoutFormattingOrCircuitTopology)
{
  const BigInt negative = -(BigInt{1} << 64) + 1;
  const auto   value    = busValueFromInteger(negative, 65);
  EXPECT_EQ(integerFromBusValue(value, Signedness::SIGNED), negative);
  EXPECT_EQ(integerFromBusValue(value), (BigInt{1} << 64) + 1);
  EXPECT_EQ(integerFromBusValue(BusValue{}), 0);
  EXPECT_TRUE(busValueFromInteger(negative, 0).empty());
  for (const auto state : {State::UNKNOWN, State::HIGH_IMPEDANCE, State::ERROR})
    EXPECT_THROW((void)integerFromBusValue(BusValue(65, state)), std::invalid_argument);
}
