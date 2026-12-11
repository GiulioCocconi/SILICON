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

#include <core/busValueArithmetic.hpp>
#include <gtest/gtest.h>

using namespace SILICON::core;

TEST(BusValueArithmeticHeaderTest, ExposesValueOperationsWithoutCircuitTopology)
{
  const BusValue three{State::HIGH, State::HIGH};
  const BusValue one{State::HIGH, State::LOW};

  EXPECT_EQ(three + one, (BusValue{State::LOW, State::LOW, State::HIGH}));
  EXPECT_EQ(twosComplement(three), one);
  EXPECT_EQ(compare(three, one), std::partial_ordering::greater);
  EXPECT_EQ(shift(three, 1), one);
  EXPECT_EQ(shift(three, -1), (BusValue{State::LOW, State::HIGH}));
  EXPECT_EQ(multiply(three, one),
            (BusValue{State::HIGH, State::HIGH, State::LOW, State::LOW}));
  EXPECT_EQ(divide(three, one), (std::pair{BusValue{State::HIGH, State::HIGH},
                                           BusValue{State::LOW, State::LOW}}));
}
