/*
  Copyright (c) 2027. Giulio Cocconi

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

#include <QiCad/Worksheet.hpp>
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <fstream>
#include <iterator>
#include <string>

namespace {
qicad::Result<qicad::worksheet::Content> parseFixture(const char* path)
{
  std::ifstream file(path, std::ios::binary);
  if (!file)
    return std::unexpected(
        qicad::Error{qicad::ErrorCode::IoError, std::string("Cannot open ") + path});
  return qicad::parseWorksheet(std::string(std::istreambuf_iterator<char>(file), {}));
}
}  // namespace

TEST(WorksheetParser, ReadsSiliconSample)
{
  const auto worksheet = parseFixture(SILICON_WORKSHEET_SAMPLE);
  ASSERT_TRUE(worksheet.has_value()) << worksheet.error().message;
  EXPECT_EQ(worksheet->version, 20231118);
  EXPECT_EQ(worksheet->setup.leftMargin, 10.0);
  ASSERT_FALSE(worksheet->items.empty());
  const auto* frame =
      std::get_if<qicad::worksheet::GeometryItem>(&worksheet->items.front());
  ASSERT_NE(frame, nullptr);
  EXPECT_TRUE(std::holds_alternative<qicad::Rectangle>(frame->geometry));
  EXPECT_EQ(frame->anchor, qicad::worksheet::Anchor::LeftTop);
  EXPECT_EQ(frame->endAnchor, qicad::worksheet::Anchor::RightBottom);
  EXPECT_TRUE(std::ranges::any_of(worksheet->items, [](const auto& item) {
    const auto* text = std::get_if<qicad::worksheet::TextItem>(&item);
    return text && text->text.text == "${#} / ${##}";
  }));
  const auto* logo =
      std::get_if<qicad::worksheet::GeometryItem>(&worksheet->items.back());
  ASSERT_NE(logo, nullptr);
  const auto* bitmap = std::get_if<qicad::Bitmap>(&logo->geometry);
  ASSERT_NE(bitmap, nullptr);
  const std::array<std::uint8_t, 8> pngSignature{137, 80, 78, 71, 13, 10, 26, 10};
  ASSERT_GE(bitmap->data.size(), pngSignature.size());
  EXPECT_TRUE(std::equal(pngSignature.begin(), pngSignature.end(), bitmap->data.begin()));
}

TEST(WorksheetParser, ReadsUpstreamFixture)
{
  const auto worksheet = parseFixture(QICAD_WORKSHEET_FIXTURE);
  ASSERT_TRUE(worksheet.has_value()) << worksheet.error().message;
  ASSERT_EQ(worksheet->items.size(), 10);
  const auto& text = std::get<qicad::worksheet::TextItem>(worksheet->items[5]);
  EXPECT_EQ(text.text.text, "${TITLE}");
  EXPECT_EQ(text.placement.angle.degrees(), 90.0);
  ASSERT_TRUE(text.text.justification.has_value());
  EXPECT_EQ(text.text.justification->vertical, qicad::VerticalJustification::Top);
  const auto& polygon = std::get<qicad::Polygon>(
      std::get<qicad::worksheet::GeometryItem>(worksheet->items[8]).geometry);
  EXPECT_EQ(polygon.contours.size(), 2);
}

TEST(WorksheetParser, ReadsLegacyTextAndHexBitmap)
{
  const auto worksheet = qicad::parseWorksheet(R"(
    (page_layout
      (tbtext "%T\n\"second line\"")
      (bitmap (pngdata (data 89 50 4e 47) (data 0d 0a 1a 0a))))
  )");
  ASSERT_TRUE(worksheet.has_value()) << worksheet.error().message;
  const auto& text = std::get<qicad::worksheet::TextItem>(worksheet->items[0]);
  EXPECT_EQ(text.text.text, "${TITLE}\n\"second line\"");
  const auto& bitmap = std::get<qicad::Bitmap>(
      std::get<qicad::worksheet::GeometryItem>(worksheet->items[1]).geometry);
  EXPECT_EQ(bitmap.data, (std::vector<std::uint8_t>{137, 80, 78, 71, 13, 10, 26, 10}));
}

TEST(WorksheetParser, RejectsInvalidSyntaxAndBitmapEncodings)
{
  for (const auto* input :
       {"(kicad_wks (version 20231118)", "(other (version 20231118))",
        "(kicad_wks (version 20231118) (bitmap (data \"!A==\")))",
        "(kicad_wks (version 20231118) (bitmap (pngdata (data 9))))"}) {
    SCOPED_TRACE(input);
    const auto worksheet = qicad::parseWorksheet(input);
    ASSERT_FALSE(worksheet.has_value());
    EXPECT_NE(worksheet.error().message.find("line"), std::string::npos);
  }
}
