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

#include <array>
#include <vector>

#include <QApplication>
#include <QBuffer>
#include <QGraphicsScene>
#include <QImage>
#include <QPainter>
#include <QRegularExpression>
#include <QStyleOptionGraphicsItem>
#include <gtest/gtest.h>

#include <ui/export/projectPdf.hpp>

namespace {
using namespace SILICON::ui;

TEST(ProjectPdf, WritesMixedPaperSizesInListOrder)
{
  const auto worksheet = loadExportWorksheet();
  ASSERT_TRUE(worksheet.has_value());

  PdfPage landscape;
  PdfPage portrait;
  portrait.size        = QPageSize::A4;
  portrait.orientation = QPageLayout::Portrait;
  const std::array<const PdfPage*, 2> order{&portrait, &landscape};

  QBuffer output;
  ASSERT_TRUE(output.open(QIODevice::WriteOnly));
  const auto result =
      writeProjectPdf(output, QStringLiteral("Two circuits"), *worksheet, order);
  ASSERT_TRUE(result.has_value()) << qPrintable(result.error());
  EXPECT_TRUE(output.data().startsWith("%PDF-"));
  const QRegularExpression mediaBox(
      QStringLiteral(R"(/MediaBox\s*\[0 0 (\d+)(?:\.\d+)? (\d+)(?:\.\d+)?\])"));
  auto matches = mediaBox.globalMatch(QString::fromLatin1(output.data()));
  ASSERT_TRUE(matches.hasNext());
  const auto a4 = matches.next();
  EXPECT_EQ(QSize(a4.captured(1).toInt(), a4.captured(2).toInt()),
            QPageSize(QPageSize::A4).sizePoints());
  ASSERT_TRUE(matches.hasNext());
  const auto a3 = matches.next();
  EXPECT_EQ(QSize(a3.captured(1).toInt(), a3.captured(2).toInt()),
            QPageSize(QPageSize::A3).sizePoints().transposed());
  EXPECT_FALSE(matches.hasNext());
}

TEST(ProjectPdf, RejectsPageLayoutsThatClipTheWorksheet)
{
  const auto worksheet = loadExportWorksheet();
  ASSERT_TRUE(worksheet.has_value());

  PdfPage page;
  page.size        = QPageSize::A5;
  page.orientation = QPageLayout::Portrait;
  const std::array<const PdfPage*, 1> pages{&page};
  QBuffer                             output;
  ASSERT_TRUE(output.open(QIODevice::WriteOnly));
  EXPECT_FALSE(writeProjectPdf(output, QStringLiteral("Circuit"), *worksheet, pages));
  EXPECT_TRUE(output.data().isEmpty());

  page.orientation = QPageLayout::Landscape;
  EXPECT_TRUE(writeProjectPdf(output, QStringLiteral("Circuit"), *worksheet, pages));
  EXPECT_TRUE(output.data().startsWith("%PDF-"));

  // Check that the logo can also reject a layout independently of the title block.
  auto logoWorksheet = *worksheet;
  std::erase_if(logoWorksheet.items, [](const auto& item) {
    const auto* geometry = std::get_if<qicad::worksheet::GeometryItem>(&item);
    return !geometry || !std::holds_alternative<qicad::Bitmap>(geometry->geometry);
  });
  ASSERT_EQ(logoWorksheet.items.size(), 1);
  EXPECT_TRUE(worksheet::validateWorksheetLayout(logoWorksheet, page.paperSizeMm()));
  page.orientation = QPageLayout::Portrait;
  EXPECT_FALSE(worksheet::validateWorksheetLayout(logoWorksheet, page.paperSizeMm()));

  const auto smallerWorksheet = qicad::parseWorksheet(
      R"((kicad_wks (version 20231118) (rect (start 100 25) (end 2 2))))");
  ASSERT_TRUE(smallerWorksheet.has_value());
  EXPECT_TRUE(worksheet::validateWorksheetLayout(*smallerWorksheet, page.paperSizeMm()));

  const auto tallerWorksheet = qicad::parseWorksheet(
      R"((kicad_wks (version 20231118) (rect (start 100 250) (end 2 2))))");
  ASSERT_TRUE(tallerWorksheet.has_value());
  page.size = QPageSize::A4;
  EXPECT_TRUE(worksheet::validateWorksheetLayout(*tallerWorksheet, page.paperSizeMm()));
  page.orientation = QPageLayout::Landscape;
  EXPECT_FALSE(worksheet::validateWorksheetLayout(*tallerWorksheet, page.paperSizeMm()));
}

TEST(ProjectPdf, PaintsDerivedPageNumbersAndReportsBlankEditableFields)
{
  auto templateWith = [](std::string_view number) {
    return qicad::parseWorksheet(std::string(R"wks((kicad_wks (version 20231118)
      (tbtext "${AUTHOR}" (pos 50 30))
      (tbtext ")wks") + std::string(number)
                                 + R"wks(" (pos 50 10))))wks");
  };
  const auto numbering = templateWith("${#} / ${##}");
  const auto expected  = templateWith("2 / 3");
  ASSERT_TRUE(numbering.has_value());
  ASSERT_TRUE(expected.has_value());

  PdfPage page;
  page.variables.insert(QStringLiteral("AUTHOR"), {});
  const auto paint = [&](const qicad::worksheet::Content& content,
                         QList<worksheet::TextField>*     fields) {
    QImage   image(840, 594, QImage::Format_RGB32);
    QPainter painter(&image);
    EXPECT_TRUE(
        paintPdfPage(painter, image.rect(), content, page, 2, 3, fields).has_value());
    painter.end();
    return image;
  };
  QList<worksheet::TextField> fields;
  EXPECT_EQ(paint(*numbering, &fields), paint(*expected, nullptr));
  ASSERT_EQ(fields.size(), 1);
  EXPECT_EQ(fields.first().variable, QStringLiteral("AUTHOR"));
  EXPECT_FALSE(fields.first().areaMm.isEmpty());
}

}  // namespace

int main(int argc, char** argv)
{
  testing::InitGoogleTest(&argc, argv);
  if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM"))
    qputenv("QT_QPA_PLATFORM", "offscreen");
  const QApplication app(argc, argv);
  return RUN_ALL_TESTS();
}
