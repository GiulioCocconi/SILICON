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

#include "projectPdf.hpp"

#include <algorithm>
#include <string_view>

#include <QFile>
#include <QPainter>
#include <QPdfWriter>

#include <core/projectDocument.hpp>
#include <ui/circuit/diagram/scene/diagramScene.hpp>
#include <ui/circuit/diagram/scene/diagramSceneSerializer.hpp>
#include <ui/serialization/gui_component_factory.hpp>

namespace SILICON::ui {
namespace {

  class PdfDiagramScene final : public DiagramScene {
    void drawBackground(QPainter*, const QRectF&) override {}
    void drawForeground(QPainter*, const QRectF&) override {}
  };

  QPageLayout paperLayout(const PdfPage& page)
  {
    QPageLayout layout(QPageSize(page.size), page.orientation, QMarginsF(),
                       QPageLayout::Millimeter);
    layout.setMode(QPageLayout::FullPageMode);
    return layout;
  }

}  // namespace

QSizeF PdfPage::paperSizeMm() const
{
  return paperLayout(*this).fullRect(QPageLayout::Millimeter).size();
}

QRectF PdfPage::viewportMm() const
{
  const auto paper = paperSizeMm();
  return {viewport.x() * paper.width(), viewport.y() * paper.height(),
          viewport.width() * paper.width(), viewport.height() * paper.height()};
}

bool hasExportableDrawing(const project::Document& document)
{
  if (document.getType() != project::DocumentType::Circuit)
    return false;
  const auto payload = nlohmann::json::parse(document.getContents(), nullptr, false);
  const auto visual  = payload.find("visual");
  return visual != payload.end() && visual->is_object();
}

PdfDiagram loadPdfDiagram(const project::Document&      document,
                          const project::DocumentStore& documents,
                          const core::CircuitResolver& resolver, theme::Mode mode)
{
  const ThemeEngine::ScopedRenderTheme useTheme(mode);
  auto                                 scene = std::make_unique<PdfDiagramScene>();
  scene->setDocumentStore(&documents);
  scene->setCircuitResolver(&resolver);
  scene->setSubcircuitDocumentMode(true);

  DiagramSceneSerializer serializer(*scene);
  auto                   plan = serializer.prepareDeserialize(document.getContents(),
                                                              GUIComponentFactory::instance(),
                                                              core::ComponentRegistry::instance());
  serializer.applyDeserialize(std::move(plan), false);

  QRectF bounds;
  for (auto* item : scene->items()) {
    item->setCacheMode(QGraphicsItem::NoCache);
    if (item->isVisible())
      bounds = bounds.united(item->sceneBoundingRect());
  }
  if (!bounds.isEmpty())
    bounds.adjust(-4, -4, 4, 4);
  return {std::move(scene), bounds};
}

std::expected<qicad::worksheet::Content, QString> loadExportWorksheet()
{
  QFile file(QStringLiteral(":/worksheets/silicon_template.kikad_wks"));
  if (!file.open(QIODevice::ReadOnly))
    return std::unexpected(file.errorString());
  const auto bytes = file.readAll();
  if (file.error() != QFileDevice::NoError)
    return std::unexpected(file.errorString());
  auto frame = qicad::parseWorksheet(
      std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())));
  if (!frame)
    return std::unexpected(QString::fromStdString(frame.error().message));
  return std::move(*frame);
}

QRectF initialPdfViewport(const PdfPage& page, const qicad::worksheet::Setup& setup)
{
  const auto paper = page.paperSizeMm();
  // The bundled worksheet's title block extends 49 mm above the bottom margin.
  constexpr auto titleBlockHeight = 49;
  constexpr auto inset            = 6;
  const QRectF   available(
      QPointF(setup.leftMargin + inset, setup.topMargin + inset),
      QPointF(paper.width() - setup.rightMargin - inset,
                paper.height() - setup.bottomMargin - titleBlockHeight - inset));
  const auto placed = page.diagram.bounds.isEmpty()
                          ? available
                          : fitPdfPage(available, page.diagram.bounds.size());
  return {placed.x() / paper.width(), placed.y() / paper.height(),
          placed.width() / paper.width(), placed.height() / paper.height()};
}

QRectF fitPdfPage(const QRectF& target, const QSizeF& size)
{
  const QSizeF fitted = size.scaled(target.size(), Qt::KeepAspectRatio);
  return {target.center() - QPointF(fitted.width(), fitted.height()) / 2, fitted};
}

std::expected<void, QString> paintPdfPage(QPainter& painter, const QRectF& target,
                                          const qicad::worksheet::Content& frame,
                                          const PdfPage& page, int number, int pageCount,
                                          QList<worksheet::TextField>* fields)
{
  const auto   size  = page.paperSizeMm();
  const auto   paper = fitPdfPage(target, size);
  const QRectF paperMm(QPointF(), size);
  const auto&  colors =
      page.theme == theme::Mode::Light ? theme::light().colors : theme::dark().colors;
  worksheet::Page worksheetPage{size, number, page.variables,
                                colors[theme::ColorToken::Ink]};
  worksheetPage.variables.insert(QStringLiteral("#"), QString::number(number));
  worksheetPage.variables.insert(QStringLiteral("##"), QString::number(pageCount));

  painter.save();
  painter.translate(paper.topLeft());
  painter.scale(paper.width() / size.width(), paper.height() / size.height());
  painter.setClipRect(paperMm, Qt::IntersectClip);
  painter.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing
                         | QPainter::SmoothPixmapTransform);
  painter.fillRect(paperMm, page.theme == theme::Mode::Dark
                                ? colors[theme::ColorToken::Background]
                                : QColor(Qt::white));

  if (page.diagram.scene && !page.diagram.bounds.isEmpty()) {
    const ThemeEngine::ScopedRenderTheme useTheme(page.theme);
    painter.save();
    const auto viewport = page.viewportMm();
    painter.setClipRect(viewport, Qt::IntersectClip);
    page.diagram.scene->render(&painter, fitPdfPage(viewport, page.diagram.bounds.size()),
                               page.diagram.bounds, Qt::IgnoreAspectRatio);
    painter.restore();
  }
  auto result = worksheet::paintWorksheet(painter, paperMm, frame, worksheetPage, fields);
  painter.restore();
  return result;
}

std::expected<void, QString> writeProjectPdf(QIODevice& destination, const QString& title,
                                             const qicad::worksheet::Content& frame,
                                             std::span<const PdfPage* const>  pages)
{
  if (pages.empty())
    return std::unexpected(QObject::tr("Add at least one page to export."));

  for (std::size_t row = 0; row < pages.size(); ++row) {
    const auto valid =
        worksheet::validateWorksheetLayout(frame, pages[row]->paperSizeMm());
    if (!valid)
      return std::unexpected(QObject::tr("Page %1: %2").arg(row + 1).arg(valid.error()));
  }

  QPdfWriter writer(&destination);
  writer.setTitle(title);
  writer.setCreator(QStringLiteral("SILICON"));
  writer.setResolution(300);
  if (!writer.setPageLayout(paperLayout(*pages.front())))
    return std::unexpected(QObject::tr("Cannot set the PDF page layout."));

  QPainter painter;
  if (!painter.begin(&writer))
    return std::unexpected(QObject::tr("Cannot start writing the PDF."));
  for (std::size_t row = 0; row < pages.size(); ++row) {
    const auto& page = *pages[row];
    if (row && (!writer.setPageLayout(paperLayout(page)) || !writer.newPage()))
      return std::unexpected(QObject::tr("Cannot create PDF page %1.").arg(row + 1));
    const QRectF target(writer.pageLayout().fullRectPixels(writer.resolution()));
    const auto   result =
        paintPdfPage(painter, target, frame, page, int(row + 1), int(pages.size()));
    if (!result)
      return std::unexpected(QObject::tr("Page %1: %2").arg(row + 1).arg(result.error()));
  }
  if (!painter.end())
    return std::unexpected(QObject::tr("Cannot finish writing the PDF."));
  return {};
}

}  // namespace SILICON::ui
