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

#include "worksheetRenderer.hpp"

#include <QBuffer>
#include <QCoreApplication>
#include <QFontMetricsF>
#include <QImage>
#include <QImageReader>
#include <QMarginsF>
#include <QPageLayout>
#include <QPageSize>
#include <QPainter>
#include <QPainterPath>
#include <QPdfWriter>
#include <QRegularExpression>
#include <QSaveFile>
#include <QtEndian>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

namespace SILICON::ui::worksheet {

namespace {
  using qicad::worksheet::Anchor;
  using qicad::worksheet::ItemBase;

  constexpr double defaultLineWidth   = 0.15;
  constexpr double defaultImagePpi    = 300.0;
  constexpr double millimetresPerInch = 25.4;

  bool positive(double value)
  {
    return std::isfinite(value) && value > 0;
  }

  std::expected<void, QString> validatePage(const Page&                    page,
                                            const qicad::worksheet::Setup& setup)
  {
    if (!positive(page.sizeMm.width()) || !positive(page.sizeMm.height())
        || page.number < 1)
      return std::unexpected(
          QStringLiteral("The worksheet needs a positive page size and page number."));
    if (!positive(page.sizeMm.width() - setup.leftMargin - setup.rightMargin)
        || !positive(page.sizeMm.height() - setup.topMargin - setup.bottomMargin))
      return std::unexpected(
          QStringLiteral("The worksheet margins leave no usable page area."));
    return {};
  }

  struct Placement {
    const qicad::worksheet::Setup& setup;
    qicad::Vector2d                size;
    QRectF                         usable;
    const QColor&                  ink;

    QPointF at(qicad::Point2d position, Anchor anchor, const ItemBase& item,
               std::int64_t copy) const
    {
      const auto point = qicad::worksheet::resolveCoordinate(
          {position.x(), position.y(), anchor}, setup, size, copy,
          item.incrementX.value_or(0), item.incrementY.value_or(0));
      return {point.x(), point.y()};
    }

    bool visible(const QPointF& point, std::int64_t copy) const
    {
      return copy == 0 || usable.contains(point);
    }
  };

  std::int64_t copyCount(const ItemBase& item)
  {
    return std::clamp<std::int64_t>(item.repeat.value_or(1), 1, 100);
  }

  bool visibleOnPage(const ItemBase& item, std::int64_t number)
  {
    return !item.pages
           || (*item.pages == qicad::worksheet::Pages::FirstOnly) == (number == 1);
  }

  std::string repeatedLabel(std::string_view text, std::int64_t increment,
                            std::int64_t copy)
  {
    if (text.empty() || copy == 0 || increment == 0
        || increment > std::numeric_limits<std::int64_t>::max() / copy
        || increment < std::numeric_limits<std::int64_t>::min() / copy)
      return std::string(text);

    const auto step    = increment * copy;
    const auto isDigit = [](char ch) { return ch >= '0' && ch <= '9'; };
    const char last    = text.back();
    if (isDigit(last)) {
      auto start = text.size();
      while (start > 0 && isDigit(text[start - 1]))
        --start;
      std::int64_t number{};
      const auto [end, error] =
          std::from_chars(text.data() + start, text.data() + text.size(), number);
      if (error == std::errc{} && end == text.data() + text.size()
          && step <= std::numeric_limits<std::int64_t>::max() - number)
        return std::string(text.substr(0, start)) + std::to_string(number + step);
    } else if ((last >= 'A' && last <= 'Z') || (last >= 'a' && last <= 'z')) {
      const auto index = last >= 'a' ? last - 'a' : last - 'A';
      if (step >= -index && step <= 25 - index) {
        std::string result(text);
        result.back() = static_cast<char>(last + step);
        return result;
      }
    }
    return std::string(text);
  }

  const QRegularExpression& variablePattern()
  {
    static const QRegularExpression placeholder(QStringLiteral(R"(\$\{([^{}]+)\})"));
    return placeholder;
  }

  QString expandVariables(const QString& text, const QMap<QString, QString>& variables)
  {
    auto                            matches = variablePattern().globalMatch(text);
    QString                         result;
    qsizetype                       copied = 0;
    while (matches.hasNext()) {
      const auto match = matches.next();
      result += QStringView(text).mid(copied, match.capturedStart() - copied);
      const auto value = variables.constFind(match.captured(1));
      result += value == variables.cend() ? match.captured(0) : *value;
      copied = match.capturedEnd();
    }
    result += QStringView(text).mid(copied);
    return result;
  }

  QPen linePen(double width, const QColor& ink)
  {
    return QPen(ink, width, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
  }

  template <typename Shape> const auto& segmentCoordinates(const Shape& shape)
  {
    if constexpr (std::is_same_v<Shape, qicad::Line>)
      return shape.line;
    else
      return shape.box;
  }

  template <typename Shape>
  double segmentWidth(const Shape& shape, const qicad::worksheet::Setup& setup)
  {
    const auto width = shape.lineWidth.value_or(setup.lineWidth);
    if (positive(width))
      return width;
    return positive(setup.lineWidth) ? setup.lineWidth : defaultLineWidth;
  }

  template <typename Shape>
  void drawSegment(QPainter& painter, const Shape& shape,
                   const qicad::worksheet::GeometryItem& item, const Placement& placement)
  {
    const auto& segment = segmentCoordinates(shape);
    painter.setPen(linePen(segmentWidth(shape, placement.setup), placement.ink));
    painter.setBrush(Qt::NoBrush);
    for (std::int64_t copy = 0; copy < copyCount(item); ++copy) {
      const auto start = placement.at(segment.start, item.anchor, item, copy);
      const auto end   = placement.at(segment.end, item.endAnchor, item, copy);
      if (placement.visible(start, copy) && placement.visible(end, copy)) {
        if constexpr (std::is_same_v<Shape, qicad::Line>)
          painter.drawLine(start, end);
        else
          painter.drawRect(QRectF(start, end).normalized());
      }
    }
  }

  QPainterPath polygonPath(const qicad::Polygon& polygon)
  {
    QPainterPath path;
    path.setFillRule(Qt::OddEvenFill);
    for (const auto& contour : polygon.contours) {
      if (contour.points.empty())
        continue;
      path.moveTo(contour.points.front().x(), contour.points.front().y());
      for (const auto& point : std::span(contour.points).subspan(1))
        path.lineTo(point.x(), point.y());
      path.closeSubpath();
    }

    return path;
  }

  void drawPolygon(QPainter& painter, const qicad::Polygon& polygon,
                   const qicad::worksheet::GeometryItem& item, const Placement& placement)
  {
    const auto path     = polygonPath(polygon);
    const auto position = polygon.placement.value_or(qicad::geo::RigidTransform{});
    const auto width    = polygon.lineWidth.value_or(0);
    painter.setPen(positive(width) ? linePen(width, placement.ink) : QPen(Qt::NoPen));
    painter.setBrush(placement.ink);
    for (std::int64_t copy = 0; copy < copyCount(item); ++copy) {
      const auto point = placement.at(position.position, item.anchor, item, copy);
      if (placement.visible(point, copy)) {
        QTransform transform;
        transform.translate(point.x(), point.y());
        transform.rotate(-position.angle.degrees());
        painter.drawPath(transform.map(path));
      }
    }
  }

  double bitmapPpi(QByteArrayView format, QByteArrayView bytes, const QImage& image)
  {
    if (format != "png") {
      const auto density = std::round(image.dotsPerMeterX() * millimetresPerInch / 1000);
      return density > 1 ? density : defaultImagePpi;
    }

    // QImage assigns a screen resolution when a PNG has no physical resolution chunk.
    // KiCad instead uses 300 PPI in that case.
    for (qsizetype offset = 8; bytes.size() - offset >= 12;) {
      const auto length = qFromBigEndian<quint32>(bytes.data() + offset);
      if (length > static_cast<quint64>(bytes.size() - offset - 12))
        break;
      const auto type = bytes.mid(offset + 4, 4);
      if (type == "pHYs" && length == 9 && bytes[offset + 16] == 1) {
        const auto density = std::round(qFromBigEndian<quint32>(bytes.data() + offset + 8)
                                        * millimetresPerInch / 1000);
        return density > 1 ? density : defaultImagePpi;
      }
      if (type == "IDAT")
        break;
      offset += 12 + static_cast<qsizetype>(length);
    }
    return defaultImagePpi;
  }

  struct WorksheetImage {
    QImage image;
    QSizeF size;

    QRectF at(const QPointF& center) const
    {
      return {center - QPointF(size.width() / 2, size.height() / 2), size};
    }
  };

  std::expected<WorksheetImage, QString> loadBitmap(const qicad::Bitmap& bitmap)
  {
    const auto scale = bitmap.scale.value_or(1);
    if (!positive(scale))
      return std::unexpected(QStringLiteral("A worksheet bitmap has an invalid scale."));
    QBuffer source;
    source.setData(
        QByteArray::fromRawData(reinterpret_cast<const char*>(bitmap.data.data()),
                                static_cast<qsizetype>(bitmap.data.size())));
    source.open(QIODevice::ReadOnly);
    QImageReader reader(&source);
    const auto   format = reader.format();
    if (format != "png" && format != "jpeg")
      return std::unexpected(
          QStringLiteral("A worksheet bitmap is not a PNG or JPEG image."));
    auto image = reader.read();
    if (image.isNull())
      return std::unexpected(QStringLiteral("Cannot decode a worksheet bitmap: %1")
                                 .arg(reader.errorString()));
    const auto mmPerPixel =
        scale * millimetresPerInch / bitmapPpi(format, source.data(), image);
    const QSizeF size(image.width() * mmPerPixel, image.height() * mmPerPixel);
    if (!positive(size.width()) || !positive(size.height()))
      return std::unexpected(
          QStringLiteral("A worksheet bitmap has an invalid physical size."));
    return WorksheetImage{std::move(image), size};
  }

  std::expected<void, QString> drawBitmap(QPainter& painter, const qicad::Bitmap& bitmap,
                                          const qicad::worksheet::GeometryItem& item,
                                          const Placement&                      placement)
  {
    const auto image = loadBitmap(bitmap);
    if (!image)
      return std::unexpected(image.error());
    for (std::int64_t copy = 0; copy < copyCount(item); ++copy) {
      const auto point = placement.at(bitmap.position.value_or(qicad::Point2d{}),
                                      item.anchor, item, copy);
      if (placement.visible(point, copy))
        painter.drawImage(image->at(point), image->image);
    }
    return {};
  }

  void drawText(QPainter& painter, const qicad::worksheet::TextItem& item,
                const Placement& placement, const QMap<QString, QString>& variables,
                QList<TextField>* fields)
  {
    const auto& style  = item.text.font;
    const auto  width  = style.width.value_or(placement.setup.textSize.x());
    const auto  height = style.height.value_or(placement.setup.textSize.y());
    if (!positive(width) || !positive(height))
      return;
    const auto justify = item.text.justification.value_or(qicad::Justification{
        qicad::HorizontalJustification::Left, qicad::VerticalJustification::Center});
    QFont font(style.face && !style.face->empty() ? QString::fromStdString(*style.face)
                                                  : QStringLiteral("sans-serif"));
    // Work in a fixed font coordinate space before scaling to worksheet millimetres.
    font.setPixelSize(100);
    font.setBold(style.bold.value_or(false));
    font.setItalic(style.italic.value_or(false));
    const QFontMetricsF metrics(font, painter.device());
    const auto          capHeight = metrics.capHeight();
    if (!positive(capHeight))
      return;

    painter.setFont(font);
    painter.setPen(style.color
                       ? QColor::fromRgbF(style.color->r() / 255, style.color->g() / 255,
                                          style.color->b() / 255, style.color->a())
                       : placement.ink);
    for (std::int64_t copy = 0; copy < copyCount(item); ++copy) {
      const auto origin = placement.at(item.placement.position, item.anchor, item, copy);
      if (!placement.visible(origin, copy))
        continue;
      const auto source = QString::fromStdString(
          repeatedLabel(item.text.text, item.incrementLabel.value_or(1), copy));
      const auto label = expandVariables(source, variables);
      QString    field;
      if (fields) {
        auto matches = variablePattern().globalMatch(source);
        if (matches.hasNext()) {
          const auto match = matches.next();
          if (!matches.hasNext())
            field = match.captured(1);
        }
      }
      if (label.isEmpty() && field.isEmpty())
        continue;
      const auto   lines = label.split(u'\n');
      QList<qreal> widths;
      widths.reserve(lines.size());
      for (const auto& line : lines)
        widths.push_back(metrics.horizontalAdvance(line));
      const auto maxWidth = *std::max_element(widths.cbegin(), widths.cend());
      const auto blockHeight =
          capHeight + metrics.descent() + (lines.size() - 1) * metrics.lineSpacing();
      const auto widthLimit  = item.maxLength.value_or(0);
      const auto heightLimit = item.maxHeight.value_or(0);
      const auto scaleX      = widthLimit > 0 && maxWidth > 0
                                   ? std::min(width / capHeight, widthLimit / maxWidth)
                                   : width / capHeight;
      const auto scaleY      = heightLimit > 0
                                   ? std::min(height / capHeight, heightLimit / blockHeight)
                                   : height / capHeight;
      auto       baseline    = capHeight;
      if (justify.vertical == qicad::VerticalJustification::Center)
        baseline -= blockHeight / 2;
      else if (justify.vertical == qicad::VerticalJustification::Bottom)
        baseline -= blockHeight;

      QTransform transform;
      transform.translate(origin.x(), origin.y());
      transform.rotate(-item.placement.angle.degrees());
      transform.scale(scaleX, scaleY);
      painter.save();
      painter.setWorldTransform(transform, true);
      QPainterPath hitArea;
      for (qsizetype row = 0; row < lines.size(); ++row) {
        const auto textWidth =
            !field.isEmpty() && lines[row].isEmpty() ? capHeight : widths[row];
        double x = 0;
        if (justify.horizontal == qicad::HorizontalJustification::Center)
          x = -textWidth / 2;
        else if (justify.horizontal == qicad::HorizontalJustification::Right)
          x = -textWidth;
        if (!field.isEmpty())
          hitArea.addRect(
              QRectF(x, baseline - capHeight, textWidth, capHeight + metrics.descent()));
        if (!lines[row].isEmpty())
          painter.drawText(QPointF(x, baseline), lines[row]);
        baseline += metrics.lineSpacing();
      }
      painter.restore();
      if (!field.isEmpty())
        fields->append({field, transform.map(hitArea)});
    }
  }

  Placement placeWorksheet(const qicad::worksheet::Setup& setup, const Page& page)
  {
    return {setup,
            {page.sizeMm.width(), page.sizeMm.height()},
            QRectF(QPointF(setup.leftMargin, setup.topMargin),
                   QPointF(page.sizeMm.width() - setup.rightMargin,
                           page.sizeMm.height() - setup.bottomMargin)),
            page.ink};
  }

  std::expected<QRectF, QString>
  geometryBounds(const qicad::worksheet::GeometryItem& item, const Placement& placement)
  {
    return std::visit(
        [&](const auto& shape) -> std::expected<QRectF, QString> {
          using Shape = std::decay_t<decltype(shape)>;
          if constexpr (std::is_same_v<Shape, qicad::Bitmap>) {
            const auto bitmap = loadBitmap(shape);
            if (!bitmap)
              return std::unexpected(bitmap.error());
            return bitmap->at(placement.at(shape.position.value_or(qicad::Point2d{}),
                                           item.anchor, item, 0));
          } else if constexpr (std::is_same_v<Shape, qicad::Polygon>) {
            const auto position = shape.placement.value_or(qicad::geo::RigidTransform{});
            const auto point    = placement.at(position.position, item.anchor, item, 0);
            QTransform transform;
            transform.translate(point.x(), point.y());
            transform.rotate(-position.angle.degrees());
            const auto path      = polygonPath(shape);
            const auto width     = shape.lineWidth.value_or(0);
            const auto halfWidth = positive(width) ? width / 2 : 0;
            return transform.map(path).boundingRect().adjusted(-halfWidth, -halfWidth,
                                                               halfWidth, halfWidth);
          } else {
            const auto& segment   = segmentCoordinates(shape);
            const auto  start     = placement.at(segment.start, item.anchor, item, 0);
            const auto  end       = placement.at(segment.end, item.endAnchor, item, 0);
            const auto  halfWidth = segmentWidth(shape, placement.setup) / 2;
            return QRectF(start, end)
                .normalized()
                .adjusted(-halfWidth, -halfWidth, halfWidth, halfWidth);
          }
        },
        item.geometry);
  }

  std::expected<void, QString> drawItems(QPainter&                        painter,
                                         const qicad::worksheet::Content& worksheet,
                                         const Page& page, QList<TextField>* fields)
  {
    const auto placement = placeWorksheet(worksheet.setup, page);
    for (const auto& item : worksheet.items) {
      if (const auto* text = std::get_if<qicad::worksheet::TextItem>(&item);
          text && visibleOnPage(*text, page.number)) {
        drawText(painter, *text, placement, page.variables, fields);
      } else if (const auto* geometry =
                     std::get_if<qicad::worksheet::GeometryItem>(&item);
                 geometry && visibleOnPage(*geometry, page.number)) {
        const auto result = std::visit(
            [&](const auto& shape) -> std::expected<void, QString> {
              using Shape = std::decay_t<decltype(shape)>;
              if constexpr (std::is_same_v<Shape, qicad::Bitmap>)
                return drawBitmap(painter, shape, *geometry, placement);
              else if constexpr (std::is_same_v<Shape, qicad::Polygon>)
                drawPolygon(painter, shape, *geometry, placement);
              else
                drawSegment(painter, shape, *geometry, placement);
              return {};
            },
            geometry->geometry);
        if (!result)
          return result;
      }
    }
    return {};
  }
}  // namespace

std::expected<void, QString>
validateWorksheetLayout(const qicad::worksheet::Content& worksheet, const QSizeF& sizeMm)
{
  Page page;
  page.sizeMm = sizeMm;
  if (const auto valid = validatePage(page, worksheet.setup); !valid)
    return valid;
  const auto   placement = placeWorksheet(worksheet.setup, page);
  const QRectF paper(QPointF{}, sizeMm);
  const auto   outside = [] {
    return std::unexpected(QCoreApplication::translate(
        "WorksheetRenderer",
        "The worksheet does not fit this page size and orientation."));
  };

  // Check base placements on both first and subsequent pages so pages can be reordered.
  // Additional repeats are generated according to the available space.
  for (const auto& item : worksheet.items) {
    if (const auto* text = std::get_if<qicad::worksheet::TextItem>(&item)) {
      if (!paper.contains(placement.at(text->placement.position, text->anchor, *text, 0)))
        return outside();
    } else if (const auto* geometry =
                   std::get_if<qicad::worksheet::GeometryItem>(&item)) {
      const auto bounds = geometryBounds(*geometry, placement);
      if (!bounds)
        return std::unexpected(bounds.error());
      if (!paper.contains(bounds->topLeft()) || !paper.contains(bounds->bottomRight()))
        return outside();
    }
  }
  return {};
}

std::expected<void, QString> paintWorksheet(QPainter& painter, const QRectF& target,
                                            const qicad::worksheet::Content& worksheet,
                                            const Page& page, QList<TextField>* fields)
{
  if (fields)
    fields->clear();
  if (const auto valid = validatePage(page, worksheet.setup); !valid)
    return valid;
  if (!painter.isActive() || !positive(target.width()) || !positive(target.height())
      || !std::isfinite(target.x()) || !std::isfinite(target.y()))
    return std::unexpected(QStringLiteral(
        "The worksheet needs an active painter and a valid target rectangle."));

  const auto scale = std::min(target.width() / page.sizeMm.width(),
                              target.height() / page.sizeMm.height());
  if (!positive(scale))
    return std::unexpected(
        QStringLiteral("Cannot scale the worksheet to the target rectangle."));
  const QRectF pageRect(QPointF{}, page.sizeMm);
  painter.save();
  painter.translate(target.center() - scale * pageRect.center());
  painter.scale(scale, scale);
  painter.setClipRect(pageRect, Qt::IntersectClip);
  painter.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing
                         | QPainter::SmoothPixmapTransform);
  const auto result = drawItems(painter, worksheet, page, fields);
  painter.restore();
  return result;
}

std::expected<void, QString> writeWorksheetPdf(const QString&                   path,
                                               const qicad::worksheet::Content& worksheet,
                                               const Page&                      page)
{
  if (const auto valid = validatePage(page, worksheet.setup); !valid)
    return valid;
  const auto      landscape = page.sizeMm.width() > page.sizeMm.height();
  const auto      paperSize = landscape ? page.sizeMm.transposed() : page.sizeMm;
  const QPageSize size(paperSize, QPageSize::Millimeter, QString(),
                       QPageSize::ExactMatch);
  if (!size.isValid())
    return std::unexpected(
        QStringLiteral("The worksheet page size cannot be represented in a PDF."));

  QSaveFile file(path);
  if (!file.open(QIODevice::WriteOnly))
    return std::unexpected(file.errorString());
  {
    QPdfWriter writer(&file);
    writer.setResolution(300);
    QPageLayout layout(size, landscape ? QPageLayout::Landscape : QPageLayout::Portrait,
                       QMarginsF(), QPageLayout::Millimeter);
    layout.setMode(QPageLayout::FullPageMode);
    if (!writer.setPageLayout(layout))
      return std::unexpected(QStringLiteral("Cannot set the PDF page layout."));
    QPainter painter;
    if (!painter.begin(&writer))
      return std::unexpected(QStringLiteral("Cannot start writing the worksheet PDF."));
    const auto rendered = paintWorksheet(painter, painter.viewport(), worksheet, page);
    const auto finished = painter.end();
    if (!rendered)
      return rendered;
    if (!finished)
      return std::unexpected(QStringLiteral("Cannot finish writing the worksheet PDF."));
  }
  if (!file.commit())
    return std::unexpected(file.errorString());
  return {};
}

}  // namespace SILICON::ui::worksheet
