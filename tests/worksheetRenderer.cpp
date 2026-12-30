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

#include "ui/export/worksheetRenderer.hpp"

#include <QFile>
#include <QGuiApplication>
#include <QImage>
#include <QPainter>
#include <QTemporaryDir>

#include <gtest/gtest.h>

#include <string_view>

namespace {
using namespace SILICON::ui::worksheet;

std::expected<QImage, QString> render(const qicad::worksheet::Content& worksheet,
                                      const Page&                      page = {})
{
  QImage image(1188, 840, QImage::Format_RGB32);
  image.fill(Qt::white);
  QPainter   painter(&image);
  const auto result = paintWorksheet(painter, image.rect(), worksheet, page);
  painter.end();
  if (!result)
    return std::unexpected(result.error());
  return image;
}

bool hasInk(const QImage& image, const QRect& region)
{
  for (auto y = region.top(); y <= region.bottom(); ++y)
    for (auto x = region.left(); x <= region.right(); ++x)
      if (qGray(image.pixel(x, y)) < 128)
        return true;
  return false;
}
}  // namespace

TEST(WorksheetRenderer, PaintsSampleFrameRepeatsLogoAndTitleBlock)
{
  QFile file(QStringLiteral(SILICON_WORKSHEET_SAMPLE));
  ASSERT_TRUE(file.open(QIODevice::ReadOnly));
  const auto source    = file.readAll();
  const auto worksheet = qicad::parseWorksheet(
      std::string_view(source.constData(), static_cast<std::size_t>(source.size())));
  ASSERT_TRUE(worksheet.has_value()) << worksheet.error().message;
  Page page;
  page.variables.insert(QStringLiteral("TITLE"), QStringLiteral("Demo Title"));
  const auto image = render(*worksheet, page);
  ASSERT_TRUE(image.has_value()) << qPrintable(image.error());

  EXPECT_FALSE(hasInk(*image, QRect(0, 0, 32, 32)));
  EXPECT_TRUE(hasInk(*image, QRect(50, 39, 62, 3)));     // Outer frame
  EXPECT_TRUE(hasInk(*image, QRect(50, 47, 62, 3)));     // Inner frame
  EXPECT_TRUE(hasInk(*image, QRect(439, 40, 3, 8)));     // Repeated tick at 110 mm
  EXPECT_TRUE(hasInk(*image, QRect(580, 652, 64, 82)));  // Embedded logo
  EXPECT_TRUE(hasInk(*image, QRect(697, 689, 92, 24)));  // Document title
}

TEST(WorksheetRenderer, SubstitutesInOnePassAndPreservesEmptyAndMissingValues)
{
  const auto withVariables = qicad::parseWorksheet(
      R"wks((kicad_wks (version 20231118) (tbtext "${TITLE} / ${TITLE}${EMPTY} / ${MISSING} (${#}/${##})")))wks");
  const auto literal = qicad::parseWorksheet(
      R"wks((kicad_wks (version 20231118) (tbtext "${MISSING} / ${MISSING} / ${MISSING} (3/7)")))wks");
  ASSERT_TRUE(withVariables.has_value());
  ASSERT_TRUE(literal.has_value());
  Page page;
  page.variables      = {{QStringLiteral("TITLE"), QStringLiteral("${MISSING}")},
                         {QStringLiteral("EMPTY"), QString()},
                         {QStringLiteral("#"), QStringLiteral("3")},
                         {QStringLiteral("##"), QStringLiteral("7")}};
  const auto actual   = render(*withVariables, page);
  const auto expected = render(*literal);
  ASSERT_TRUE(actual.has_value());
  ASSERT_TRUE(expected.has_value());
  EXPECT_TRUE(*actual == *expected);
}

TEST(WorksheetRenderer, PreservesTheDestinationWhenImageDecodingFails)
{
  QTemporaryDir directory;
  ASSERT_TRUE(directory.isValid());
  const auto path = directory.filePath(QStringLiteral("output"));
  QFile      file(path);
  ASSERT_TRUE(file.open(QIODevice::WriteOnly));
  ASSERT_EQ(file.write("existing data"), 13);
  file.close();

  const auto worksheet =
      qicad::parseWorksheet(R"((kicad_wks (version 20231118) (bitmap (data "eA=="))))");
  ASSERT_TRUE(worksheet.has_value());
  const auto exported = writeWorksheetPdf(path, *worksheet, {});
  ASSERT_FALSE(exported.has_value());
  EXPECT_TRUE(exported.error().contains(QStringLiteral("bitmap")));
  ASSERT_TRUE(file.open(QIODevice::ReadOnly));
  EXPECT_EQ(file.readAll(), "existing data");
}

int main(int argc, char** argv)
{
  testing::InitGoogleTest(&argc, argv);
  if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM"))
    qputenv("QT_QPA_PLATFORM", "offscreen");
  const QGuiApplication app(argc, argv);
  return RUN_ALL_TESTS();
}
