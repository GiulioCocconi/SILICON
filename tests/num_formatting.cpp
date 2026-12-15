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

#include "tests.hpp"

#include <core/wireUtils.hpp>
#include <utils/num_formatting.hpp>

#include <string>
#include <tuple>
#include <vector>

using namespace SILICON::core;

TEST(NumFormattingTest, FormatsKnownValues)
{
  const auto value = busValueFromBits("1010");

  EXPECT_EQ(formatValue(value, BusValueFormat::Raw), "1010");
  EXPECT_EQ(formatValue(value, BusValueFormat::Unsigned), "10");
  EXPECT_EQ(formatValue(value, BusValueFormat::Signed), "-6");
  EXPECT_EQ(formatValue(value, BusValueFormat::Hex), "0xA");
  EXPECT_EQ(formatValue(value, BusValueFormat::Oct), "0o12");
  EXPECT_EQ(formatValue(value, BusValueFormat::Bin), "0b1010");
  EXPECT_EQ(formatValue(busValueFromInteger(10, 8), BusValueFormat::Hex, 2), "0x0A");
}

TEST(NumFormattingTest, MaxValueHasNoMachineIntegerWidthLimit)
{
  EXPECT_EQ(maxValueForBusWidth(4), busValueFromBits("1111"));
  EXPECT_EQ(maxValueForBusWidth(128), BusValue(128, State::HIGH));
}

TEST(NumFormattingTest, ParsesSupportedNumericFormats)
{
  for (const auto& [text, expectedFormat, expectedWidth] :
       std::vector<std::tuple<std::string, BusValueFormat, std::size_t>>{
           {"42", BusValueFormat::Unsigned, 6},
           {" 0x2a ", BusValueFormat::Hex, 8},
           {"0o52", BusValueFormat::Oct, 6},
           {"0b101010", BusValueFormat::Bin, 6}}) {
    const auto [value, format] = valueFromStr(text);
    EXPECT_EQ(format, expectedFormat);
    EXPECT_EQ(value.size(), expectedWidth);
    EXPECT_EQ(formatValue(value, BusValueFormat::Unsigned), "42");
  }

  const auto [hexWithE, format] = valueFromStr("0xFE");
  EXPECT_EQ(format, BusValueFormat::Hex);
  EXPECT_EQ(hexWithE, busValueFromBits("11111110"));
}

TEST(NumFormattingTest, ParsesFourStateRawValuesAsMsbFirst)
{
  const auto [binaryValue, binaryFormat] = valueFromStr("1010");
  EXPECT_EQ(binaryFormat, BusValueFormat::Raw);
  EXPECT_EQ(binaryValue, busValueFromBits("1010"));

  const auto [value, format] = valueFromStr("10xz");
  EXPECT_EQ(format, BusValueFormat::Raw);
  EXPECT_EQ(value,
            BusValue({State::HIGH_IMPEDANCE, State::UNKNOWN, State::LOW, State::HIGH}));
  EXPECT_EQ(formatValue(value, BusValueFormat::Raw), "10XZ");
  EXPECT_EQ(formatValue(value, BusValueFormat::Hex), "10XZ");
}

TEST(NumFormattingTest, RejectsInvalidInput)
{
  EXPECT_EQ(valueFromStr("").format, BusValueFormat::Unknown);
  EXPECT_EQ(valueFromStr("0b102").format, BusValueFormat::Unknown);
  EXPECT_EQ(valueFromStr("10Q1").format, BusValueFormat::Unknown);
  EXPECT_EQ(valueFromStr("10E1").format, BusValueFormat::Unknown);
  EXPECT_EQ(valueFromStr("-0x2a").format, BusValueFormat::Unknown);
  EXPECT_THROW((void)busValueFromBits("10Q1"), std::invalid_argument);
}

TEST(NumFormattingTest, SignedUsesTwosComplementWidth)
{
  EXPECT_EQ(formatValue(busValueFromBits("1111"), BusValueFormat::Signed), "-1");
  EXPECT_EQ(formatValue(busValueFromBits("1000"), BusValueFormat::Signed), "-8");
  EXPECT_EQ(formatValue(busValueFromBits("0111"), BusValueFormat::Signed), "7");

  const auto [negative, format] = valueFromStr("-42");
  EXPECT_EQ(format, BusValueFormat::Signed);
  EXPECT_EQ(formatValue(negative, BusValueFormat::Signed), "-42");
}

TEST(NumFormattingTest, ResizesParsedSignedValuesWithTwosComplementSemantics)
{
  const auto expectResize = [](const std::string_view text, const std::size_t width,
                               const std::string_view expected) {
    const auto resized = resizeParsedValue(valueFromStr(text), width);
    ASSERT_TRUE(resized) << text << " at " << width << " bits";
    EXPECT_EQ(formatValue(*resized, BusValueFormat::Raw), expected);
  };

  expectResize("-1", 1, "1");
  expectResize("-1", 4, "1111");
  expectResize("-1", 8, "11111111");
  expectResize("-8", 4, "1000");
  expectResize("-8", 8, "11111000");
  expectResize("127", 8, "01111111");

  EXPECT_FALSE(resizeParsedValue(valueFromStr("-9"), 4));
  EXPECT_FALSE(resizeParsedValue(valueFromStr("+128"), 8));
}

TEST(NumFormattingTest, ResizesUnsignedAndRawValuesWithZeroExtension)
{
  EXPECT_EQ(resizeParsedValue(valueFromStr("255"), 8), busValueFromBits("11111111"));
  EXPECT_FALSE(resizeParsedValue(valueFromStr("256"), 8));
  EXPECT_EQ(resizeParsedValue(valueFromStr("0b101"), 8), busValueFromBits("00000101"));
  EXPECT_EQ(resizeParsedValue(valueFromStr("X"), 8), BusValue(8, State::UNKNOWN));

  const auto wide = valueFromStr("36893488147419103231");
  EXPECT_TRUE(resizeParsedValue(wide, 65));
  EXPECT_FALSE(resizeParsedValue(wide, 64));
}

TEST(NumFormattingTest, NumericFitChecksAreSeparateFromBitVectorNormalization)
{
  EXPECT_TRUE(SILICON::wireUtils::fitsUnsigned(busValueFromBits("000001"), 4));
  EXPECT_FALSE(SILICON::wireUtils::fitsUnsigned(busValueFromBits("100001"), 4));
  EXPECT_TRUE(SILICON::wireUtils::fitsSigned(busValueFromBits("11111"), 1));
  EXPECT_TRUE(SILICON::wireUtils::fitsSigned(busValueFromBits("11000"), 4));
  EXPECT_FALSE(SILICON::wireUtils::fitsSigned(busValueFromBits("10111"), 4));

  EXPECT_EQ(SILICON::wireUtils::normalizeBusValue(busValueFromBits("100001"), 4),
            busValueFromBits("0001"));
  EXPECT_EQ(SILICON::wireUtils::normalizeBusValue(busValueFromBits("1"), 4, State::HIGH),
            busValueFromBits("1111"));
}

TEST(NumFormattingTest, SupportsValuesWiderThanMachineIntegers)
{
  EXPECT_EQ(formatValue(BusValue(65, State::HIGH), BusValueFormat::Unsigned),
            "36893488147419103231");
  EXPECT_EQ(
      formatValue(busValueFromBits("1" + std::string(64, '0')), BusValueFormat::Signed),
      "-18446744073709551616");

  const auto [wide, format] = valueFromStr("36893488147419103231");
  EXPECT_EQ(format, BusValueFormat::Unsigned);
  EXPECT_EQ(wide, BusValue(65, State::HIGH));
}

TEST(NumFormattingTest, RoundTripsArbitraryPrecisionValuesAcrossNumericBases)
{
  const std::string decimal =
      "115792089237316195423570985008687907853269984665640564039457584007913129639935";
  const auto value = BusValue(256, State::HIGH);

  EXPECT_EQ(formatValue(value, BusValueFormat::Unsigned), decimal);
  EXPECT_EQ(valueFromStr(decimal).value, value);
  EXPECT_EQ(valueFromStr("000" + decimal).value, value);

  const auto hex = valueFromStr("0x" + std::string(64, 'F'));
  EXPECT_EQ(hex.format, BusValueFormat::Hex);
  EXPECT_EQ(hex.value, value);
  EXPECT_EQ(formatValue(hex.value, BusValueFormat::Hex), "0x" + std::string(64, 'F'));

  const auto octal = valueFromStr("0o" + std::string(86, '7'));
  EXPECT_EQ(octal.format, BusValueFormat::Oct);
  EXPECT_EQ(octal.value.size(), 258);
  EXPECT_EQ(formatValue(octal.value, BusValueFormat::Oct), "0o" + std::string(86, '7'));
}

TEST(NumFormattingTest, PreservesExplicitBaseWidthsWhenParsingLeadingZeroes)
{
  EXPECT_EQ(valueFromStr("0b0001").value, busValueFromBits("0001"));
  EXPECT_EQ(valueFromStr("0x01").value, busValueFromBits("00000001"));
  EXPECT_EQ(valueFromStr("0o01").value, busValueFromBits("000001"));
}

TEST(NumFormattingTest, FormatsWidthLimitedIntegers)
{
  EXPECT_EQ(formatInteger(0xf3, BusValueFormat::Signed, 8), "-13");
  EXPECT_EQ(formatInteger(0xf3, BusValueFormat::Unsigned, 8), "243");
  EXPECT_EQ(formatInteger(0xf3, BusValueFormat::Bin, 8), "11110011");
  EXPECT_EQ(formatInteger(0xf3, BusValueFormat::Oct, 8), "363");
  EXPECT_EQ(formatInteger(0x0ff3, BusValueFormat::Signed, 16), "4083");
  EXPECT_EQ(formatInteger(0xffffffffffffffffULL, BusValueFormat::Signed, 64), "-1");
}

TEST(NumFormattingTest, ParsesWidthLimitedIntegers)
{
  EXPECT_EQ(parseInteger("-128", BusValueFormat::Signed, 8), 0x80);
  EXPECT_EQ(parseInteger("127", BusValueFormat::Signed, 8), 0x7f);
  EXPECT_EQ(parseInteger("255", BusValueFormat::Unsigned, 8), 0xff);
  EXPECT_EQ(parseInteger("0b11110011", BusValueFormat::Bin, 8), 0xf3);
  EXPECT_EQ(parseInteger("0o363", BusValueFormat::Oct, 8), 0xf3);
  EXPECT_EQ(parseInteger("0xF3", BusValueFormat::Hex, 8), 0xf3);
  EXPECT_EQ(parseInteger("18446744073709551615", BusValueFormat::Unsigned, 64),
            BigInt("18446744073709551615"));
  EXPECT_FALSE(parseInteger("-129", BusValueFormat::Signed, 8));
  EXPECT_FALSE(parseInteger("128", BusValueFormat::Signed, 8));
  EXPECT_FALSE(parseInteger("256", BusValueFormat::Unsigned, 8));
  EXPECT_FALSE(parseInteger("0b102", BusValueFormat::Bin, 8));
  EXPECT_FALSE(parseInteger("1", BusValueFormat::Raw, 8));
  EXPECT_FALSE(parseInteger("1", BusValueFormat::Unknown, 8));
}

TEST(NumFormattingTest, FormatsArbitraryPrecisionIntegers)
{
  const BigInt value("340282366920938463463374607431768211455");
  EXPECT_EQ(formatInteger(value, BusValueFormat::Unsigned, 128), value.str());
  EXPECT_EQ(formatInteger(value, BusValueFormat::Signed, 128), "-1");
  EXPECT_EQ(formatInteger(value, BusValueFormat::Hex, 128), std::string(32, 'F'));
  EXPECT_EQ(formatInteger(value, BusValueFormat::Oct, 128), "3" + std::string(42, '7'));
  EXPECT_EQ(formatInteger(value, BusValueFormat::Bin, 128), std::string(128, '1'));
  EXPECT_EQ(formatInteger(value, BusValueFormat::Unsigned, 65), "36893488147419103231");
  EXPECT_EQ(formatInteger(value, BusValueFormat::Unsigned, 8), "255");
  EXPECT_EQ(formatInteger(value, BusValueFormat::Bin, 129), "0" + std::string(128, '1'));
  EXPECT_EQ(formatInteger(-value, BusValueFormat::Unsigned, 128), "1");
  EXPECT_EQ(formatInteger(-1, BusValueFormat::Hex, 128), std::string(32, 'F'));

  const BigInt minimum = -(BigInt{1} << 127);
  EXPECT_EQ(formatInteger(minimum, BusValueFormat::Signed, 128), minimum.str());
}

TEST(NumFormattingTest, ParsesArbitraryPrecisionIntegersAcrossNumericBases)
{
  const BigInt maximum("340282366920938463463374607431768211455");
  EXPECT_EQ(parseInteger(maximum.str(), BusValueFormat::Unsigned, 128), maximum);
  EXPECT_EQ(parseInteger(" +" + maximum.str() + " ", BusValueFormat::Unsigned, 128),
            maximum);
  EXPECT_EQ(parseInteger("0x" + std::string(32, 'F'), BusValueFormat::Hex, 128), maximum);
  EXPECT_EQ(parseInteger("0o3" + std::string(42, '7'), BusValueFormat::Oct, 128),
            maximum);
  EXPECT_EQ(parseInteger("0b" + std::string(128, '1'), BusValueFormat::Bin, 128),
            maximum);

  const BigInt overflow = maximum + 1;
  EXPECT_FALSE(parseInteger(overflow.str(), BusValueFormat::Unsigned, 128));
  EXPECT_FALSE(parseInteger("0x1" + std::string(32, '0'), BusValueFormat::Hex, 128));
  EXPECT_FALSE(parseInteger("0o4" + std::string(42, '0'), BusValueFormat::Oct, 128));
  EXPECT_FALSE(parseInteger("0b1" + std::string(128, '0'), BusValueFormat::Bin, 128));
}

TEST(NumFormattingTest, ParsesArbitraryPrecisionSignedBounds)
{
  const BigInt signBit = BigInt{1} << 127;
  const BigInt minimum = -signBit;
  const BigInt maximum = signBit - 1;
  EXPECT_EQ(parseInteger(minimum.str(), BusValueFormat::Signed, 128), signBit);
  EXPECT_EQ(parseInteger(maximum.str(), BusValueFormat::Signed, 128), maximum);
  EXPECT_EQ(parseInteger("-1", BusValueFormat::Signed, 128), (BigInt{1} << 128) - 1);
  EXPECT_EQ(parseInteger("-0", BusValueFormat::Signed, 128), 0);

  const BigInt underflow = minimum - 1;
  EXPECT_FALSE(parseInteger(underflow.str(), BusValueFormat::Signed, 128));
  EXPECT_FALSE(parseInteger(signBit.str(), BusValueFormat::Signed, 128));
}

TEST(NumFormattingTest, ConvertsArbitraryPrecisionIntegersToFixedWidthBusValues)
{
  const BigInt value = (BigInt{1} << 128) + 5;
  EXPECT_EQ(busValueFromInteger(value, 129),
            busValueFromBits("1" + std::string(125, '0') + "101"));
  EXPECT_EQ(busValueFromInteger(value, 8), busValueFromBits("00000101"));
  EXPECT_EQ(busValueFromInteger(0, 128), BusValue(128, State::LOW));
  EXPECT_TRUE(busValueFromInteger(value, 0).empty());
}

TEST(NumFormattingTest, ConvertsBusValuesToUnsignedArbitraryPrecisionIntegers)
{
  const BigInt value = (BigInt{1} << 128) + 5;
  EXPECT_EQ(integerFromBusValue(busValueFromInteger(value, 256)), value);
  EXPECT_EQ(integerFromBusValue(busValueFromBits("1111")), 15);
  EXPECT_EQ(integerFromBusValue(BusValue(128, State::LOW)), 0);
  EXPECT_EQ(integerFromBusValue({}), 0);
}

TEST(NumFormattingTest, RejectsNonbinaryBusValuesWhenConvertingToIntegers)
{
  EXPECT_THROW((void)integerFromBusValue(busValueFromBits("10X1")),
               std::invalid_argument);
  EXPECT_THROW((void)integerFromBusValue(busValueFromBits("10Z1")),
               std::invalid_argument);
}

TEST(NumFormattingTest, ConvertsNegativeIntegersToTwosComplementBusValues)
{
  EXPECT_EQ(busValueFromInteger(-1, 1), busValueFromBits("1"));
  EXPECT_EQ(busValueFromInteger(-1, 128), BusValue(128, State::HIGH));
  EXPECT_EQ(busValueFromInteger(-8, 4), busValueFromBits("1000"));
  EXPECT_EQ(busValueFromInteger(-8, 8), busValueFromBits("11111000"));
  EXPECT_EQ(busValueFromInteger(-129, 8), busValueFromBits("01111111"));
  EXPECT_TRUE(busValueFromInteger(-1, 0).empty());

  const BigInt minimum = -(BigInt{1} << 127);
  EXPECT_EQ(busValueFromInteger(minimum, 128),
            busValueFromBits("1" + std::string(127, '0')));
  EXPECT_EQ(busValueFromInteger(minimum + 5, 128),
            busValueFromBits("1" + std::string(124, '0') + "101"));
  EXPECT_EQ(busValueFromInteger(minimum - 1, 128),
            busValueFromBits("0" + std::string(127, '1')));
  EXPECT_EQ(busValueFromInteger(minimum - 5, 8), busValueFromBits("11111011"));
}

TEST(NumFormattingTest, EnforcesIntegerWidthsAndFormats)
{
  EXPECT_THROW((void)formatInteger(1, BusValueFormat::Unsigned, 0),
               std::invalid_argument);
  EXPECT_THROW((void)formatInteger(1, BusValueFormat::Raw, 128), std::invalid_argument);
  EXPECT_THROW((void)formatInteger(1, BusValueFormat::Unknown, 128),
               std::invalid_argument);
  EXPECT_FALSE(parseInteger("1", BusValueFormat::Unsigned, 0));
  EXPECT_FALSE(parseInteger("", BusValueFormat::Unsigned, 128));
  EXPECT_FALSE(parseInteger("-1", BusValueFormat::Unsigned, 128));
  EXPECT_FALSE(parseInteger("+", BusValueFormat::Signed, 128));
  EXPECT_EQ(parseInteger("-1", BusValueFormat::Signed, 1), 1);
  EXPECT_EQ(parseInteger("0", BusValueFormat::Signed, 1), 0);
  EXPECT_FALSE(parseInteger("1", BusValueFormat::Signed, 1));
}

TEST(NumFormattingTest, KeepsPrefixesPaddingAndSignedParsingWidths)
{
  const auto value = busValueFromBits("1010");
  EXPECT_EQ(formatValue(value, BusValueFormat::Bin, 8), "0b00001010");
  EXPECT_EQ(formatValue(value, BusValueFormat::Raw, 8), "1010");
  EXPECT_EQ(formatValue(value, BusValueFormat::Unsigned, 4), "0010");
  EXPECT_EQ(formatValue(value, BusValueFormat::Signed, 4), "00-6");
  EXPECT_EQ(formatValue(busValueFromBits("1Z0X"), BusValueFormat::Bin, 8), "1Z0X");
  for (const auto text : {"-0", "-1", "-2", "-8", "-42", "-128"}) {
    const auto   parsed = valueFromStr(text);
    const BigInt number(text);
    const BigInt magnitude = -number;
    const auto   bits = magnitude == 0 ? 1 : boost::multiprecision::msb(magnitude) + 1;
    EXPECT_EQ(parsed.format, BusValueFormat::Signed);
    EXPECT_EQ(parsed.value.size(), bits + 1);
    EXPECT_EQ(integerFromBusValue(parsed.value, Signedness::SIGNED), number);
  }
}
