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

#pragma once

#include <QColor>
#include <QList>
#include <QMap>
#include <QPainterPath>
#include <QSizeF>
#include <QString>
#include <QiCad/Worksheet.hpp>

#include <cstdint>
#include <expected>

class QPainter;
class QRectF;

namespace SILICON::ui::worksheet {

struct Page {
  QSizeF                 sizeMm{297, 210};
  std::int64_t           number = 1;
  QMap<QString, QString> variables;
  QColor                 ink = Qt::black;
};

struct TextField {
  QString      variable;
  QPainterPath areaMm;
};

// Checks fixed geometry and text anchors against the physical paper.
[[nodiscard]] std::expected<void, QString>
validateWorksheetLayout(const qicad::worksheet::Content& worksheet, const QSizeF& sizeMm);

// Fits the page in target at its physical aspect ratio and paints the worksheet over the
// caller's background. Optional text fields are reported in worksheet millimetres.
[[nodiscard]] std::expected<void, QString>
paintWorksheet(QPainter& painter, const QRectF& target,
               const qicad::worksheet::Content& worksheet, const Page& page,
               QList<TextField>* fields = nullptr);

// Writes a single-page PDF to the supplied path.
[[nodiscard]] std::expected<void, QString>
writeWorksheetPdf(const QString& path, const qicad::worksheet::Content& worksheet,
                  const Page& page);

}  // namespace SILICON::ui::worksheet
