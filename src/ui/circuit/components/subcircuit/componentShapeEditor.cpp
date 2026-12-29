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

#include "componentShapeEditor.hpp"

#include <algorithm>
#include <functional>
#include <memory>
#include <stdexcept>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QFrame>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QResizeEvent>
#include <QScopedValueRollback>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QUndoStack>
#include <QVBoxLayout>

#include <core/projectContext.hpp>
#include <core/projectDocument.hpp>
#include <core/subcircuit.hpp>
#include <ui/circuit/components/graphicalLogicComponent.hpp>
#include <ui/circuit/components/subcircuit/geometry.hpp>
#include <ui/circuit/components/subcircuit/metadata.hpp>
#include <ui/circuit/components/subcircuit/utils.hpp>
#include <ui/circuit/diagram/portGeometry.hpp>
#include <ui/circuit/diagram/undoCommands.hpp>
#include <ui/project/projectSession.hpp>
#include <ui/shell/fileDialogUtils.hpp>
#include <ui/shell/icons.hpp>
#include <ui/shell/inputDialogUtils.hpp>
#include <ui/shell/theme.hpp>

namespace SILICON::ui {
using namespace SILICON::core;

namespace {

  [[nodiscard]] std::vector<Bus>
  previewBuses(const std::vector<GraphicalSubcircuitPortMetadata>& ports)
  {
    std::vector<Bus> buses;
    buses.reserve(ports.size());
    for (const auto& port : ports)
      buses.emplace_back(static_cast<unsigned short>(std::max(1U, port.busSize)));
    return buses;
  }

  void sanitizePortPositions(GraphicalSubcircuitMetadata& metadata)
  {
    const auto size          = subcircuitShapeSize(metadata);
    const auto rect          = shapeRect(size);
    const bool usesSvg       = metadata.shapeMode == SubcircuitShapeMode::Svg;
    const auto positionPorts = [&](auto& ports, bool input) {
      for (std::size_t i = 0; i < ports.size(); ++i) {
        auto& port = ports[i];
        if (usesSvg && metadata.positioning == PortPositioning::Automatic) {
          port.position = automaticSvgPortPosition(size, input, i, ports.size());
        } else {
          const auto position = metadata.positioning == PortPositioning::Automatic
                                    ? automaticPortPosition(size, input, i, ports.size())
                                    : port.position;
          if (!usesSvg || !isPortPositionOutside(position, rect))
            port.position = sanitizePortPosition(position, rect);
        }
      }
    };
    positionPorts(metadata.inputs, true);
    positionPorts(metadata.outputs, false);
  }

  class PreviewSubcircuitComponent : public Component {
  public:
    explicit PreviewSubcircuitComponent(const GraphicalSubcircuitMetadata& metadata)
      : Component(previewBuses(metadata.inputs), previewBuses(metadata.outputs))
    {
    }

    std::string_view typeName() const override { return SubcircuitComponent::Type; }
  };

  class PreviewPortItem : public QGraphicsItem {
  public:
    PreviewPortItem(QString label, bool inputPort, QSize shapeSize,
                    QGraphicsItem* parent = nullptr)
      : QGraphicsItem(parent),
        label(std::move(label)),
        inputPort(inputPort),
        m_shapeSize(shapeSize)
    {
      setFlag(QGraphicsItem::ItemIsMovable);
      setFlag(QGraphicsItem::ItemSendsGeometryChanges);
      setAcceptHoverEvents(true);
      setCursor(Qt::OpenHandCursor);
      setZValue(2);
    }

    void setConstrainPosition(std::function<QPointF(const QPointF&)> callback)
    {
      constrainPosition = std::move(callback);
    }

    void setPositionChanged(std::function<void(const QPointF&)> callback)
    {
      positionChanged = std::move(callback);
    }

    QRectF boundingRect() const override
    {
      const auto bounds =
          label.isEmpty() ? markerRect() : markerRect().united(labelRect());
      return bounds.adjusted(-4, -4, 4, 4);
    }

    void paint(QPainter* painter, const QStyleOptionGraphicsItem* option,
               QWidget* widget) override
    {
      Q_UNUSED(option);
      Q_UNUSED(widget);

      const QColor portColor = inputPort
                                   ? ThemeEngine::getColor(theme::ColorToken::Blue)
                                   : ThemeEngine::getColor(theme::ColorToken::Orange);
      painter->setRenderHint(QPainter::Antialiasing);
      painter->setPen(
          QPen(ThemeEngine::getColor(theme::ColorToken::Ink), hovered ? 3 : 2));
      painter->setBrush(hovered ? portColor.lighter(125) : portColor);
      painter->drawEllipse(markerRect());

      if (!label.isEmpty()) {
        painter->setPen(ThemeEngine::getColor(theme::ColorToken::Ink));
        painter->setFont(QFont("NovaMono", 9));
        painter->drawText(labelRect(), Qt::AlignCenter, label);
      }
    }

  protected:
    QVariant itemChange(GraphicsItemChange change, const QVariant& value) override
    {
      if (change == QGraphicsItem::ItemPositionChange && constrainPosition)
        return constrainPosition(value.toPointF());
      if (change == QGraphicsItem::ItemPositionHasChanged && positionChanged)
        positionChanged(pos());
      return QGraphicsItem::itemChange(change, value);
    }

    void hoverEnterEvent(QGraphicsSceneHoverEvent* event) override
    {
      hovered = true;
      update();
      QGraphicsItem::hoverEnterEvent(event);
    }

    void hoverLeaveEvent(QGraphicsSceneHoverEvent* event) override
    {
      hovered = false;
      update();
      QGraphicsItem::hoverLeaveEvent(event);
    }

    void mousePressEvent(QGraphicsSceneMouseEvent* event) override
    {
      setCursor(Qt::ClosedHandCursor);
      QGraphicsItem::mousePressEvent(event);
    }

    void mouseReleaseEvent(QGraphicsSceneMouseEvent* event) override
    {
      setCursor(Qt::OpenHandCursor);
      QGraphicsItem::mouseReleaseEvent(event);
    }

  private:
    [[nodiscard]] PortSide currentSide() const
    {
      return nearestPortSide(DiagramScene::snapToGrid(pos()), shapeRect(m_shapeSize))
          .first;
    }

    [[nodiscard]] QRectF markerRect() const
    {
      constexpr qreal RADIUS = 6.0;
      return {-RADIUS, -RADIUS, RADIUS * 2.0, RADIUS * 2.0};
    }

    [[nodiscard]] QRectF labelRect() const
    {
      const QFontMetricsF metrics(QFont("NovaMono", 9));
      const QRectF        text = metrics.boundingRect(label).adjusted(-6, -3, 6, 3);
      constexpr qreal     GAP  = 8.0;

      switch (currentSide()) {
        case PortSide::LEFT:
          return {-GAP - text.width(), -text.height() / 2.0, text.width(), text.height()};
        case PortSide::RIGHT:
          return {GAP, -text.height() / 2.0, text.width(), text.height()};
        case PortSide::UP:
          return {-text.width() / 2.0, -GAP - text.height(), text.width(), text.height()};
        case PortSide::DOWN:
          return {-text.width() / 2.0, GAP, text.width(), text.height()};
      }
      std::unreachable();
    }

    QString                                label;
    bool                                   inputPort = true;
    QSize                                  m_shapeSize;
    bool                                   hovered = false;
    std::function<QPointF(const QPointF&)> constrainPosition;
    std::function<void(const QPointF&)>    positionChanged;
  };

  class ShapePreviewWidget : public QGraphicsView {
  public:
    explicit ShapePreviewWidget(QWidget* parent = nullptr)
      : QGraphicsView(parent), scene(new QGraphicsScene(this))
    {
      setScene(scene);
      setMinimumSize(460, 320);
      setRenderHint(QPainter::Antialiasing);
      setDragMode(QGraphicsView::NoDrag);
      setFrameShape(QFrame::StyledPanel);
    }

    void setPortMovedCallback(
        std::function<void(bool inputPort, std::size_t index, QPoint position)> callback)
    {
      portMovedCallback = std::move(callback);
    }

    void setMetadata(const GraphicalSubcircuitMetadata& metadata)
    {
      shapeSize = subcircuitShapeSize(metadata);
      rebuild(metadata);
    }

    void setPortPosition(bool inputPort, std::size_t index, const QPoint& position)
    {
      auto& visuals = inputPort ? inputVisuals : outputVisuals;
      if (index >= visuals.size())
        return;

      const QScopedValueRollback guard(suppressCallbacks, true);
      visuals[index]->setPos(sanitizePortPosition(position, shapeRect(shapeSize)));
    }

  protected:
    void resizeEvent(QResizeEvent* event) override
    {
      QGraphicsView::resizeEvent(event);
      fitPreview();
    }

    void drawBackground(QPainter* painter, const QRectF& rect) override
    {
      QGraphicsView::drawBackground(painter, rect);
      if (transform().m11() * GRID_SIZE < 3)
        return;

      // Paint with the current theme instead of storing colors in scene items.
      const QRectF sceneBounds = scene->sceneRect();
      const QPen   gridPen(ThemeEngine::getColor(theme::ColorToken::Grid), 1);
      painter->setPen(gridPen);
      for (qreal x = sceneBounds.left(); x <= sceneBounds.right();
           x += DiagramScene::GRID_SIZE) {
        painter->drawLine(QLineF(x, sceneBounds.top(), x, sceneBounds.bottom()));
      }
      for (qreal y = sceneBounds.top(); y <= sceneBounds.bottom();
           y += DiagramScene::GRID_SIZE) {
        painter->drawLine(QLineF(sceneBounds.left(), y, sceneBounds.right(), y));
      }
    }

  private:
    void rebuild(const GraphicalSubcircuitMetadata& metadata)
    {
      scene->clear();
      component = nullptr;
      inputVisuals.clear();
      outputVisuals.clear();

      addComponent(metadata);

      addPorts(metadata.inputs, true, metadata.printPortNames);
      addPorts(metadata.outputs, false, metadata.printPortNames);
      updateComponentPorts();
      const qreal gridMargin = gridToPixels(EXTERNAL_PORT_MARGIN_GRID + 3);
      QRectF      bounds(-gridMargin, -gridMargin, shapeSize.width() + gridMargin * 2,
                         shapeSize.height() + gridMargin * 2);
      if (metadata.shapeMode == SubcircuitShapeMode::Svg)
        bounds = bounds.united(scene->itemsBoundingRect());
      scene->setSceneRect(bounds);
      fitPreview();
    }

    void addComponent(const GraphicalSubcircuitMetadata& metadata)
    {
      component = new GraphicalLogicComponent(
          std::make_shared<PreviewSubcircuitComponent>(metadata),
          makeSubcircuitShape(metadata), nullptr, false);
      component->setZValue(1);
      scene->addItem(component);
    }

    void addPorts(const std::vector<GraphicalSubcircuitPortMetadata>& ports,
                  bool inputPort, bool printPortNames)
    {
      auto& visuals = inputPort ? inputVisuals : outputVisuals;
      visuals.reserve(ports.size());

      for (std::size_t index = 0; index < ports.size(); ++index) {
        const auto& port = ports[index];
        const auto  name = QString::fromStdString(port.name);

        auto* item =
            new PreviewPortItem(printPortNames ? name : QString{}, inputPort, shapeSize);
        item->setToolTip(name);
        item->setPos(port.position);
        item->setConstrainPosition([this](const QPointF& position) {
          return sanitizePortPosition(position, shapeRect(shapeSize));
        });
        item->setPositionChanged([this, inputPort, index](const QPointF& position) {
          auto& visuals = inputPort ? inputVisuals : outputVisuals;
          if (index >= visuals.size())
            return;
          updateComponentPorts();
          if (!suppressCallbacks && portMovedCallback)
            portMovedCallback(inputPort, index, position.toPoint());
        });
        scene->addItem(item);

        visuals.push_back(item);
      }
    }

    std::vector<PortPair> previewPortPairs(const std::vector<PreviewPortItem*>& visuals,
                                           bool inputPort) const
    {
      std::vector<PortPair> pairs;
      pairs.reserve(visuals.size());
      for (const auto* item : visuals) {
        pairs.emplace_back(item->toolTip().isEmpty()
                               ? QString(inputPort ? "input" : "output")
                               : item->toolTip(),
                           item->pos().toPoint());
      }
      return pairs;
    }

    void updateComponentPorts()
    {
      if (!component)
        return;

      component->setPorts(previewPortPairs(inputVisuals, true),
                          previewPortPairs(outputVisuals, false));
    }

    void fitPreview()
    {
      if (!scene || scene->sceneRect().isEmpty())
        return;
      fitInView(scene->sceneRect(), Qt::KeepAspectRatio);
    }

    QGraphicsScene*                                scene     = nullptr;
    GraphicalLogicComponent*                       component = nullptr;
    QSize                                          shapeSize;
    std::vector<PreviewPortItem*>                  inputVisuals;
    std::vector<PreviewPortItem*>                  outputVisuals;
    bool                                           suppressCallbacks = false;
    std::function<void(bool, std::size_t, QPoint)> portMovedCallback;
  };

  QTableWidget*
  makePortPositionTable(const std::vector<GraphicalSubcircuitPortMetadata>& ports,
                        QWidget*                                            parent)
  {
    auto* table = new QTableWidget(parent);
    table->setColumnCount(4);
    table->setHorizontalHeaderLabels(
        {QObject::tr("Name"), QObject::tr("X"), QObject::tr("Y"), QObject::tr("Bus")});
    table->setRowCount(static_cast<int>(ports.size()));

    for (int row = 0; row < static_cast<int>(ports.size()); ++row) {
      const auto& port = ports[static_cast<std::size_t>(row)];
      auto*       name = new QTableWidgetItem(QString::fromStdString(port.name));
      name->setFlags(name->flags() & ~Qt::ItemIsEditable);
      table->setItem(row, 0, name);
      const auto gridPosition = pixelsToGrid(port.position);
      table->setItem(row, 1, new QTableWidgetItem(QString::number(gridPosition.x())));
      table->setItem(row, 2, new QTableWidgetItem(QString::number(gridPosition.y())));
      auto* bus = new QTableWidgetItem(QString::number(port.busSize));
      bus->setFlags(bus->flags() & ~Qt::ItemIsEditable);
      table->setItem(row, 3, bus);
    }
    table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    table->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    table->horizontalHeader()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
    return table;
  }

  void setPortTablePosition(QTableWidget* table, int row, const QPoint& position)
  {
    if (row < 0 || row >= table->rowCount())
      return;

    const QSignalBlocker blocker(table);
    Q_UNUSED(blocker);
    const auto gridPosition = pixelsToGrid(position);
    table->item(row, 1)->setText(QString::number(gridPosition.x()));
    table->item(row, 2)->setText(QString::number(gridPosition.y()));
  }

  void setPortTablePositions(QTableWidget*                                       table,
                             const std::vector<GraphicalSubcircuitPortMetadata>& ports)
  {
    const int rowCount = std::min(table->rowCount(), static_cast<int>(ports.size()));
    for (int row = 0; row < rowCount; ++row)
      setPortTablePosition(table, row, ports[static_cast<std::size_t>(row)].position);
  }

}  // namespace

void editGraphicalSubcircuitShape(const std::string& slug, ProjectSession& session,
                                  QUndoStack* undoStack, QWidget* parent)
{
  if (slug.empty())
    return;

  const auto path = SILICON::project::documentPathForSlug(
      SILICON::project::DocumentType::Circuit, slug);
  const auto* document = session.projectContext().documents().find(path);
  if (!document)
    return;

  const auto json = nlohmann::json::parse(document->getContents(), nullptr, false);
  if (!json.is_object())
    return;
  auto draft = std::make_shared<GraphicalSubcircuitMetadata>(
      synchronizeGraphicalSubcircuitMetadata(
          json,
          parseGraphicalSubcircuitMetadata(json).value_or(GraphicalSubcircuitMetadata{}),
          &session.circuitResolver()));
  sanitizePortPositions(*draft);

  auto* dialog = new QDialog(parent);
  dialog->setWindowTitle(QObject::tr("Edit shape"));
  dialog->resize(860, 560);
  auto* layout = new QVBoxLayout(dialog);
  auto* body   = new QHBoxLayout();
  layout->addLayout(body);

  auto* preview = new ShapePreviewWidget(dialog);
  preview->setMetadata(*draft);
  body->addWidget(preview, 1);

  auto* controls = new QVBoxLayout();
  body->addLayout(controls);

  auto* form = new QFormLayout();
  controls->addLayout(form);

  auto* shapeMode = new QComboBox(dialog);
  shapeMode->addItem(QObject::tr("Rectangle"),
                     static_cast<int>(SubcircuitShapeMode::Rectangle));
  shapeMode->addItem(QObject::tr("From SVG"), static_cast<int>(SubcircuitShapeMode::Svg));
  shapeMode->setCurrentIndex(shapeMode->findData(static_cast<int>(draft->shapeMode)));
  form->addRow(QObject::tr("Shape"), shapeMode);

  auto* uploadSvg = new QPushButton(dialog);
  form->addRow(uploadSvg);

  auto* width = new QSpinBox(dialog);
  width->setRange(1, 100);
  width->setValue(pixelsToGrid(draft->widthHeight.width()));
  auto* height = new QSpinBox(dialog);
  height->setRange(1, 100);
  height->setValue(pixelsToGrid(draft->widthHeight.height()));
  form->addRow(QObject::tr("Width"), width);
  form->addRow(QObject::tr("Height"), height);

  auto* printPortNames = new QCheckBox(QObject::tr("Print port names"), dialog);
  printPortNames->setChecked(draft->printPortNames);
  form->addRow(printPortNames);
  QObject::connect(printPortNames, &QCheckBox::toggled, dialog,
                   [draft, preview](bool checked) {
                     draft->printPortNames = checked;
                     preview->setMetadata(*draft);
                   });

  auto* inputTable  = makePortPositionTable(draft->inputs, dialog);
  auto* outputTable = makePortPositionTable(draft->outputs, dialog);
  controls->addWidget(new QLabel(QObject::tr("Inputs"), dialog));
  controls->addWidget(inputTable);
  controls->addWidget(new QLabel(QObject::tr("Outputs"), dialog));
  controls->addWidget(outputTable);

  auto updatePortTables = [draft, inputTable, outputTable] {
    setPortTablePositions(inputTable, draft->inputs);
    setPortTablePositions(outputTable, draft->outputs);
  };

  const auto markManual = [draft] { draft->positioning = PortPositioning::Manual; };

  auto refreshPreview = [draft, preview, updatePortTables] {
    sanitizePortPositions(*draft);
    updatePortTables();
    preview->setMetadata(*draft);
  };

  auto applySize = [draft, refreshPreview](int widthGrid, int heightGrid) {
    draft->autoSize    = false;
    draft->widthHeight = QSize(gridToPixels(widthGrid), gridToPixels(heightGrid));
    refreshPreview();
  };

  QObject::connect(width, &QSpinBox::valueChanged, dialog,
                   [height, applySize](int value) { applySize(value, height->value()); });
  QObject::connect(height, &QSpinBox::valueChanged, dialog,
                   [width, applySize](int value) { applySize(width->value(), value); });

  auto applyTableEdit = [draft, preview, markManual](QTableWidget* table, bool inputPort,
                                                     QTableWidgetItem* item) {
    if (!item || (item->column() != 1 && item->column() != 2))
      return;

    auto&     ports = inputPort ? draft->inputs : draft->outputs;
    const int row   = item->row();
    if (row < 0 || row >= static_cast<int>(ports.size()))
      return;

    auto& port = ports[static_cast<std::size_t>(row)];
    markManual();
    const auto currentGridPosition = pixelsToGrid(port.position);
    bool       okX                 = false;
    bool       okY                 = false;
    const int  requestedX          = table->item(row, 1)->text().toInt(&okX);
    const int  requestedY          = table->item(row, 2)->text().toInt(&okY);
    port.position                  = sanitizePortPosition(
        gridToPixels(QPoint(okX ? requestedX : currentGridPosition.x(),
                            okY ? requestedY : currentGridPosition.y())),
        shapeRect(subcircuitShapeSize(*draft)));
    setPortTablePosition(table, row, port.position);
    preview->setPortPosition(inputPort, static_cast<std::size_t>(row), port.position);
  };

  QObject::connect(inputTable, &QTableWidget::itemChanged, dialog,
                   [inputTable, applyTableEdit](QTableWidgetItem* item) {
                     applyTableEdit(inputTable, true, item);
                   });
  QObject::connect(outputTable, &QTableWidget::itemChanged, dialog,
                   [outputTable, applyTableEdit](QTableWidgetItem* item) {
                     applyTableEdit(outputTable, false, item);
                   });

  preview->setPortMovedCallback([draft, inputTable, outputTable, markManual](
                                    bool inputPort, std::size_t index, QPoint position) {
    auto& ports = inputPort ? draft->inputs : draft->outputs;
    if (index >= ports.size())
      return;

    ports[index].position = position;
    markManual();
    setPortTablePosition(inputPort ? inputTable : outputTable, static_cast<int>(index),
                         position);
  });

  auto* buttons =
      new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, dialog);
  layout->addWidget(buttons);

  auto updateSvgControls = [draft, form, uploadSvg, width, height, buttons] {
    const bool usesSvg = draft->shapeMode == SubcircuitShapeMode::Svg;
    const bool hasSvg  = usesSvg && svg::rendererFromData(draft->svgSource);
    form->setRowVisible(uploadSvg, usesSvg);
    form->setRowVisible(width, !usesSvg);
    form->setRowVisible(height, !usesSvg);
    uploadSvg->setText(hasSvg ? QObject::tr("Replace SVG…") : QObject::tr("Choose SVG…"));
    buttons->button(QDialogButtonBox::Ok)->setEnabled(!usesSvg || hasSvg);
  };
  updateSvgControls();

  QObject::connect(shapeMode, &QComboBox::currentIndexChanged, dialog,
                   [draft, shapeMode, refreshPreview, updateSvgControls] {
                     draft->shapeMode = static_cast<SubcircuitShapeMode>(
                         shapeMode->currentData().toInt());
                     refreshPreview();
                     updateSvgControls();
                   });
  QObject::connect(
      uploadSvg, &QPushButton::clicked, dialog,
      [draft, dialog, refreshPreview, updateSvgControls] {
        fileDialog::openFileContent(
            dialog, QObject::tr("Choose SVG"), QObject::tr("SVG files (*.svg)"),
            [draft, dialog, refreshPreview, updateSvgControls](const QString&,
                                                               const QByteArray& source) {
              if (!dialog->isVisible() || draft->shapeMode != SubcircuitShapeMode::Svg)
                return;
              if (!svg::rendererFromData(source)) {
                inputDialog::warning(dialog, QObject::tr("Choose SVG"),
                                     QObject::tr("Could not load this SVG. Choose a "
                                                 "valid SVG with all artwork embedded."));
                return;
              }
              draft->svgSource = source;
              refreshPreview();
              updateSvgControls();
            });
      });

  QObject::connect(buttons, &QDialogButtonBox::accepted, dialog, &QDialog::accept);
  QObject::connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
  QObject::connect(
      dialog, &QDialog::accepted, dialog,
      [draft, path, undoStack, parent, &session,
       projectHandle = session.projectContextHandle()] {
        try {
          const auto project = projectHandle.lock();
          if (project.get() != &session.projectContext())
            return;

          const auto* currentDocument = project->documents().find(path);
          if (!currentDocument)
            return;

          const auto json     = nlohmann::json::parse(currentDocument->getContents());
          const auto previous = json.find("graphicalComponent");
          const auto next     = nlohmann::json(graphicalSubcircuitMetadataToJson(*draft));
          if (previous != json.end() && *previous == next)
            return;

          auto apply = [path, projectHandle](const std::string& metadataJson) {
            const auto project = projectHandle.lock();
            if (!project)
              return;
            const auto* document = project->documents().find(path);
            if (!document)
              return;

            auto contents = nlohmann::ordered_json::parse(document->getContents());
            if (metadataJson.empty())
              contents.erase("graphicalComponent");
            else
              contents["graphicalComponent"] =
                  nlohmann::ordered_json::parse(metadataJson);
            project->upsertDocument({path, contents.dump(2)});
          };
          if (undoStack) {
            undoStack->push(new MetadataEditCommand(
                QObject::tr("Edit Subcircuit Shape"),
                previous == json.end() ? std::string{} : previous->dump(), next.dump(),
                std::move(apply)));
          } else {
            apply(next.dump());
          }
        } catch (const std::exception& e) {
          SILICON::ui::inputDialog::warning(parent, QObject::tr("Edit shape"), e.what());
        }
      });

#ifdef __EMSCRIPTEN__
  dialog->setAttribute(Qt::WA_DeleteOnClose);
  dialog->open();
#else
  dialog->exec();
  delete dialog;
#endif
}

}  // namespace SILICON::ui
