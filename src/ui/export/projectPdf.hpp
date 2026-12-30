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

#include "worksheetRenderer.hpp"

#include <expected>
#include <memory>
#include <span>
#include <string>

#include <QGraphicsScene>
#include <QPageLayout>

#include <ui/shell/theme.hpp>

class QIODevice;

namespace SILICON::core {
class CircuitResolver;
}

namespace SILICON::project {
class Document;
class DocumentStore;
}  // namespace SILICON::project

namespace SILICON::ui {

struct PdfDiagram {
  std::unique_ptr<QGraphicsScene> scene;
  QRectF                          bounds;
};

struct PdfPage {
  std::string              documentPath;
  QString                  documentTitle;
  QPageSize::PageSizeId    size        = QPageSize::A3;
  QPageLayout::Orientation orientation = QPageLayout::Landscape;
  theme::Mode              theme       = theme::Mode::Light;
  QRectF                   viewport;  // Fractions of the paper width and height.
  QMap<QString, QString>   variables;
  PdfDiagram               diagram;

  [[nodiscard]] QSizeF paperSizeMm() const;
  [[nodiscard]] QRectF viewportMm() const;
};

[[nodiscard]] bool       hasExportableDrawing(const project::Document& document);
[[nodiscard]] PdfDiagram loadPdfDiagram(const project::Document&      document,
                                        const project::DocumentStore& documents,
                                        const core::CircuitResolver&  resolver,
                                        theme::Mode                   mode);
[[nodiscard]] std::expected<qicad::worksheet::Content, QString> loadExportWorksheet();
[[nodiscard]] QRectF initialPdfViewport(const PdfPage&                 page,
                                        const qicad::worksheet::Setup& setup);
[[nodiscard]] QRectF fitPdfPage(const QRectF& target, const QSizeF& size);
[[nodiscard]] std::expected<void, QString>
paintPdfPage(QPainter& painter, const QRectF& target,
             const qicad::worksheet::Content& frame, const PdfPage& page, int number,
             int pageCount, QList<worksheet::TextField>* fields = nullptr);
[[nodiscard]] std::expected<void, QString>
writeProjectPdf(QIODevice& destination, const QString& title,
                const qicad::worksheet::Content& frame,
                std::span<const PdfPage* const>  pages);

}  // namespace SILICON::ui
