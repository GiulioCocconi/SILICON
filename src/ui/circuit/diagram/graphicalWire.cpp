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

#include "graphicalWire.hpp"
#include <QFontInfo>

#include "utils/ranges_wrapper.hpp"

#include <QDebug>
#include <QGraphicsSceneMouseEvent>
#include <QLineF>
#include <algorithm>
#include <atomic>
#include <ranges>
#include <stdexcept>
#include <unordered_set>

#include <core/wire.hpp>  // Gives access to State enum for coloring
#include <ui/circuit/diagram/undoCommands.hpp>
#include <ui/circuit/diagram/wireManager.hpp>
#include <ui/circuit/diagram/wireRouting.hpp>
#include <ui/shell/siliconWindow.hpp>
#include <ui/shell/theme.hpp>

namespace SILICON::ui {
using namespace SILICON::core;

namespace {
  std::atomic<uint64_t> nextGraphicalWireRouteId{1};
}

// --- Graphical Wire --------------------------------------------------------------------

GraphicalWire::GraphicalWire() : routeId(nextGraphicalWireRouteId++) {}

void GraphicalWire::restoreRouteId(const uint64_t id)
{
  routeId           = id;
  uint64_t expected = nextGraphicalWireRouteId.load();
  while (expected <= id
         && !nextGraphicalWireRouteId.compare_exchange_weak(expected, id + 1)) {}
}

GraphicalWire::GraphicalWire(unsigned int busSize) : GraphicalWire()
{
  setBusSize(busSize);
}

void GraphicalWire::addSegment(GraphicalWireSegment* segment)
{
  if (!segment || segments.contains(segment))
    return;

  segments.insert(segment);
}

void GraphicalWire::removeSegment(GraphicalWireSegment* segment)
{
  segments.erase(segment);
}

void GraphicalWire::setBusSize(unsigned int size)
{
  bus.setSize(size);
}

void GraphicalWire::clearBusState()
{
  runtimeBus.reset();
  for (const auto& wire : electricalBus())
    if (wire)
      wire->clearDrivers();
}

void GraphicalWire::setConnectionError(std::optional<QString> reason)
{
  if (reason == connectionError)
    return;

  this->connectionError = reason;
  for (auto* segment : getSegments()) {
    segment->setToolTip(reason.value_or(""));
    segment->update();
  }
}

QColor GraphicalWire::getColor() const
{
  if (connectionError.has_value())
    return ThemeEngine::getColor(theme::ColorToken::Error);

  const auto& bus = runtimeBus ? *runtimeBus : electricalBus();
  // Show simulation state visually for single wires
  if (bus.size() == 1 && bus[0]) {
    switch (bus[0]->getCurrentState()) {
      case State::HIGH: return ThemeEngine::getColor(theme::ColorToken::Orange);
      case State::LOW: return ThemeEngine::getColor(theme::ColorToken::Lorange);
      case State::HIGH_IMPEDANCE: return ThemeEngine::getColor(theme::ColorToken::Grey);
      case State::UNKNOWN: return ThemeEngine::getColor(theme::ColorToken::Violet);
      default:
        qWarning() << "Unhandled wire status in getColor()";
        return ThemeEngine::getColor(theme::ColorToken::Violet);
    }
  }
  return ThemeEngine::getColor(theme::ColorToken::Green);
}

QColor GraphicalWire::getColor(const GraphicalWire* w)
{
  if (!w)
    return ThemeEngine::getColor(theme::ColorToken::Blue);
  return w->getColor();
}

std::vector<QPointF> GraphicalWire::getVertices() const
{
  std::vector<QPointF> vertices;

  for (const auto segment : segments) {
    const auto scenePoints = segment->getScenePoints();
    const auto sceneFirst  = scenePoints.front();
    const auto sceneLast   = scenePoints.back();

    if (!segment->isFirstPointJunction())
      vertices.push_back(sceneFirst);
    if (!segment->isLastPointJunction())
      vertices.push_back(sceneLast);
  }

  return vertices;
}

QPainterPath GraphicalWire::shape() const
{
  QPainterPath combinedPath;

  for (const auto segment : segments)
    combinedPath.addPath(segment->mapToScene(segment->centerlineShape()).simplified());

  return combinedPath;
}

// --- GraphicalWireSegment --------------------------------------------------------------

GraphicalWireSegment::GraphicalWireSegment(QPointF firstPoint, QGraphicsItem* parent)
  : GraphicalItem(ItemCategory::WireSegment, parent)
{
  setFlag(QGraphicsItem::ItemSendsGeometryChanges);
  setFlag(QGraphicsItem::ItemIsSelectable, true);
  setAcceptHoverEvents(true);

  // Convert scene coordinate to local coordinate if we have a parent
  if (parent)
    firstPoint = mapFromScene(firstPoint);

  points.push_back(firstPoint);
  updatePath();
}

void GraphicalWireSegment::updateTopology()
{
  if (graphicalWire && graphicalWire->getManager()) {
    graphicalWire->getManager()->updateSegmentTopology(this);
  }
}

void GraphicalWireSegment::setGraphicalWire(GraphicalWire* newWire)
{
  if (graphicalWire == newWire)
    return;

  // Keep a reference to the old wire before we overwrite it
  GraphicalWire* oldWire = graphicalWire;

  if (oldWire)
    oldWire->removeSegment(this);

  // Assign the new wire, or create a brand new one using the old wire's manager
  if (newWire) {
    graphicalWire = newWire;
  } else {
    // Because of the early return at the top, oldWire is guaranteed to be non-null here
    if (!oldWire)
      throw std::logic_error("setGraphicalWire: oldWire is null unexpectedly");

    auto* oldManager = oldWire->getManager();
    if (!oldManager)
      throw std::logic_error("setGraphicalWire: old wire has no manager");

    graphicalWire = oldManager->createWire(1).get();
  }

  if (!graphicalWire)
    throw std::logic_error("setGraphicalWire: failed to create wire");
  graphicalWire->addSegment(this);
}

void GraphicalWireSegment::setShowPoints(const std::vector<QPointF>& newShowPoints)
{
  std::vector<QPointF> localPoints;
  localPoints.reserve(newShowPoints.size());
  for (const auto& pt : newShowPoints)
    localPoints.push_back(mapFromScene(pt));

  this->showPoints = localPoints;
  updatePath();
}

void GraphicalWireSegment::addPoints()
{
  if (points.empty()) {
    points           = std::move(showPoints);
    this->showPoints = {};
    updatePath();
    return;
  }

  std::vector<QPointF> proposed = points;
  proposed.insert(proposed.end(), showPoints.begin(), showPoints.end());
  proposed = canonicalizeOrthogonalRoute(std::move(proposed));
  if (!isOrthogonalRoute(proposed) || orthogonalRouteSelfIntersects(proposed)) {
    qDebug() << "[GraphicalWireSegment] addPoints: invalid or self-intersecting route, "
                "points NOT added";
    return;
  }

  points = std::move(proposed);
  showPoints.clear();
  updatePath();
}

void GraphicalWireSegment::updatePath()
{
  const auto previousBounds = boundingRect();
  prepareGeometryChange();
  points = canonicalizeOrthogonalRoute(std::move(points));
  path.clear();
  showPath.clear();

  path.moveTo(this->points[0]);

  for (unsigned int i = 1; i < this->points.size(); i++)
    path.lineTo(this->points[i]);

  if (!this->showPoints.empty()) {
    showPath.moveTo(this->lastPoint());
    for (auto showPoint : this->showPoints)
      showPath.lineTo(showPoint);
  }
  if (boundingRect() == previousBounds)
    return;
  if (auto* diagram = qobject_cast<DiagramScene*>(scene()))
    diagram->expandSceneBounds(sceneBoundingRect());
}

// --- Painting --------------------------------------------------------------------------

void GraphicalWireSegment::paint(QPainter*                       painter,
                                 const QStyleOptionGraphicsItem* option, QWidget* widget)
{
  const int    size  = graphicalWire ? graphicalWire->getBus().size() : 1;
  const QColor color = GraphicalWire::getColor(graphicalWire);

  // Draw main path and showPath
  painter->setPen(QPen(color, 3));
  painter->drawPath(path);

  painter->setPen(QPen(ThemeEngine::getColor(theme::ColorToken::Error), 3));
  painter->drawPath(showPath);

  // Draw junction ellipses independently: a segment may connect two junctions.
  if (firstJunction) {
    painter->setPen(QPen(color, 3));
    painter->drawEllipse(points.front(), 3, 3);
  }
  if (lastJunction) {
    painter->setPen(QPen(color, 3));
    painter->drawEllipse(points.back(), 3, 3);
  }

  // Draw hovered / selected points
  if (isSelected()) {
    painter->setPen(Qt::NoPen);
    for (size_t i = 0; i < points.size(); ++i) {
      const bool hovered = hoveredPointIndex && i == *hoveredPointIndex;
      QColor pointColor  = ThemeEngine::getColor(hovered ? theme::ColorToken::ErrorHover
                                                         : theme::ColorToken::ErrorFill);
      if (!hovered)
        pointColor.setAlpha(160);
      painter->setBrush(pointColor);
      painter->drawEllipse(points[i], POINT_RADIUS, POINT_RADIUS);
    }
  }

  /* Bus decorations (slashes and size boxes) *
   *       0   1   2   3   4   5   6          *
   *       |  [ ]  |       |  [ ]  |          */

  const qreal totalLength     = path.length();
  const bool  drawDecorations = (size > 1) && (totalLength >= 2 * INTERVAL);

  if (!drawDecorations)
    return;

  painter->setPen(QPen(color, 2.0));
  QFont font("NovaMono");
  // Resolve pixel-sized application fonts before scaling the bus label.
  font.setPointSizeF(QFontInfo(painter->font()).pointSizeF() * 0.8);
  painter->setFont(font);

  const QString   sizeText = QString::number(size);
  const QRectF    boxRect(-BOX_WIDTH / 2.0, -BOX_HEIGHT / 2.0, BOX_WIDTH, BOX_HEIGHT);
  constexpr qreal HALF_LEN = SLASH_LENGTH / 2.0;

  int counter = 0;
  for (qreal dist = INTERVAL; dist < totalLength; dist += INTERVAL, ++counter) {
    const bool drawSlash = (counter % 2 == 0);
    const bool drawBox   = ((counter - 1) % 4 == 0);

    // Skip expensive path math if we aren't drawing anything this iteration
    if (!drawSlash && !drawBox)
      continue;

    const qreal percent   = path.percentAtLength(dist);
    const qreal pathAngle = path.angleAtPercent(percent);

    painter->save();

    // Move the coordinate system's origin to the center of our slash
    painter->translate(path.pointAtPercent(percent));

    // Rotate the coordinate system. `angleAtPercent()` is counter-clockwise whilst
    // `rotate()` is clockwise, we use a negative angle to align.
    painter->rotate(-pathAngle);

    if (drawSlash) {
      // Now that the coordinate system is aligned with the path we can draw a simple
      // rotated line.
      painter->rotate(SLASH_ANGLE);
      painter->drawLine(QPointF(-HALF_LEN, 0), QPointF(HALF_LEN, 0));
    } else if (drawBox) {
      // Rotate the coordinate system back to the original position in order not to
      // write the size upside down
      if (pathAngle == 180.0)
        painter->rotate(180.0);

      painter->setBrush(ThemeEngine::getColor(theme::ColorToken::Internal));
      painter->drawRoundedRect(boxRect, 5, 5);
      painter->setBrush(ThemeEngine::getColor(theme::ColorToken::Ink));
      painter->drawText(boxRect, sizeText, QTextOption(Qt::AlignCenter));
    }

    painter->restore();
  }
}

QRectF GraphicalWireSegment::boundingRect() const
{
  return this->path.boundingRect()
      .united(this->showPath.boundingRect())
      .adjusted(-5, -5, 5, 5)
      .adjusted(-BOX_HEIGHT / 2, -BOX_HEIGHT / 2, BOX_HEIGHT / 2, BOX_HEIGHT / 2);
}

QPainterPath GraphicalWireSegment::shape() const
{
  QPainterPathStroker stroker;
  stroker.setWidth(2 * GRAB_RADIUS);
  return stroker.createStroke(this->path);
}

QPainterPath GraphicalWireSegment::centerlineShape() const
{
  return QPainterPathStroker().createStroke(path);
}

bool GraphicalWireSegment::isPointOnPath(const QPointF point) const
{
  constexpr qreal HIT_WIDTH = 10.0;
  if (points.size() == 1)
    return QLineF(point, points.front()).length() <= HIT_WIDTH / 2.0;

  QPainterPathStroker stroker;
  stroker.setWidth(HIT_WIDTH);
  return stroker.createStroke(path).contains(point);
}

std::vector<QPointF> GraphicalWireSegment::getScenePoints() const
{
  return points | std::views::transform([this](const QPointF& point) {
           return mapToScene(point);
         })
         | std::ranges::to<std::vector>();
}
void GraphicalWireSegment::setPoints(std::vector<QPointF> newPoints)
{
  if (newPoints.empty())
    throw std::invalid_argument("setPoints: points must not be empty");
  prepareGeometryChange();
  points = std::move(newPoints);
  updatePath();
}

std::optional<size_t> GraphicalWireSegment::pointIndexAt(const QPointF localPos) const
{
  for (size_t i = 0; i < points.size(); ++i) {
    if (QLineF(localPos, points[i]).length() <= GRAB_RADIUS)
      return i;
  }
  return std::nullopt;
}

std::optional<size_t> GraphicalWireSegment::edgeIndexAt(const QPointF localPos) const
{
  constexpr qreal radiusSq = GRAB_RADIUS * GRAB_RADIUS;

  for (auto [i, segment] :
       points | SILICON::views::adjacent<2> | SILICON::views::enumerate) {
    auto [p1, p2] = segment;

    const QPointF dir   = p2 - p1;
    const qreal   dirSq = QPointF::dotProduct(dir, dir);

    if (qFuzzyIsNull(dirSq))  // Safer and faster than length() == 0
      continue;

    const qreal t = QPointF::dotProduct(localPos - p1, dir) / dirSq;

    // Only check distance if the projection falls on the segment bounds
    if (t >= 0.0 && t <= 1.0) {
      const QPointF diff = localPos - (p1 + dir * t);
      if (QPointF::dotProduct(diff, diff) <= radiusSq)
        return static_cast<size_t>(i);
    }
  }

  return std::nullopt;
}

void GraphicalWireSegment::setFirstPointJunction(bool v)
{
  if (firstJunction == v)
    return;

  firstJunction = v;
  update();
}

void GraphicalWireSegment::setLastPointJunction(bool v)
{
  if (lastJunction == v)
    return;

  lastJunction = v;
  update();
}

bool GraphicalWireSegment::isAlignedWith(const GraphicalWireSegment* other) const
{
  if (!other)
    throw std::invalid_argument("isAlignedWith: other is null");
  if (other == this)
    throw std::logic_error("isAlignedWith: cannot compare segment with itself");
  if (points.size() < 2 || other->points.size() < 2)
    throw std::logic_error("isAlignedWith: segments must have at least 2 points");
  if (!scene())
    throw std::logic_error("isAlignedWith: segment not in a scene");

  struct Endpoint {
    QPointF point;
    QPointF inwardDirection;
  };

  const std::array endpoints = {
      Endpoint{mapToScene(points.front()),
               mapToScene(points[1]) - mapToScene(points.front())},
      Endpoint{mapToScene(points.back()),
               mapToScene(points[points.size() - 2]) - mapToScene(points.back())},
  };
  const std::array otherEndpoints = {
      Endpoint{other->mapToScene(other->points.front()),
               other->mapToScene(other->points[1])
                   - other->mapToScene(other->points.front())},
      Endpoint{other->mapToScene(other->points.back()),
               other->mapToScene(other->points[other->points.size() - 2])
                   - other->mapToScene(other->points.back())},
  };

  for (const Endpoint& endpoint : endpoints) {
    for (const Endpoint& otherEndpoint : otherEndpoints) {
      if (endpoint.point != otherEndpoint.point)
        continue;

      const QPointF& a     = endpoint.inwardDirection;
      const QPointF& b     = otherEndpoint.inwardDirection;
      const qreal    cross = a.x() * b.y() - a.y() * b.x();
      const qreal    dot   = a.x() * b.x() + a.y() * b.y();

      // Sharing an endpoint is not enough: at a junction only the two opposite,
      // collinear arms form the trunk. Perpendicular arms must remain branches.
      if (qFuzzyIsNull(cross) && dot < 0.0)
        return true;
    }
  }
  return false;
}

void GraphicalWireSegment::mousePressEvent(QGraphicsSceneMouseEvent* event)
{
  if (event->button() == Qt::LeftButton) {
    auto*      ds        = qobject_cast<DiagramScene*>(scene());
    const bool selecting = event->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier);
    if (ds && !selecting && !(isSelected() && ds->hasWireGroupSelection())
        && ds->beginWireDrag(this, event->scenePos(), event->pos())) {
      if (!isSelected())
        ds->clearSelection();
      setSelected(true);
      event->accept();
      return;
    }
  }
  GraphicalItem::mousePressEvent(event);
}

void GraphicalWireSegment::mouseMoveEvent(QGraphicsSceneMouseEvent* event)
{
  auto* ds = qobject_cast<DiagramScene*>(scene());
  if (ds && ds->isDraggingWire(this)) {
    ds->updateWireDrag(this, event->scenePos());
    event->accept();
    return;
  }
  GraphicalItem::mouseMoveEvent(event);
}

void GraphicalWireSegment::mouseReleaseEvent(QGraphicsSceneMouseEvent* event)
{
  auto* ds = qobject_cast<DiagramScene*>(scene());
  if (!ds || !ds->isDraggingWire(this)) {
    GraphicalItem::mouseReleaseEvent(event);
    return;
  }
  if (event->button() != Qt::LeftButton)
    return;
  ds->finishWireDrag(this);
  event->accept();
}

void GraphicalWireSegment::hoverMoveEvent(QGraphicsSceneHoverEvent* event)
{
  auto* ds = qobject_cast<DiagramScene*>(scene());
  if (!ds || ds->getInteractionMode() != InteractionMode::NORMAL_MODE) {
    GraphicalItem::hoverMoveEvent(event);
    return;
  }

  auto newHovered = pointIndexAt(event->pos());
  if (newHovered != hoveredPointIndex) {
    hoveredPointIndex = newHovered;
    update();
  }

  const auto edgeIndex = edgeIndexAt(event->pos());
  if (newHovered)
    setCursor(Qt::SizeAllCursor);
  else if (edgeIndex)
    setCursor(points[*edgeIndex].y() == points[*edgeIndex + 1].y() ? Qt::SizeVerCursor
                                                                   : Qt::SizeHorCursor);
  else
    unsetCursor();

  GraphicalItem::hoverMoveEvent(event);
}

void GraphicalWireSegment::modeChanged(const InteractionMode mode)
{
  GraphicalItem::modeChanged(mode);
  unsetCursor();
  if (mode != InteractionMode::NORMAL_MODE && hoveredPointIndex.has_value()) {
    hoveredPointIndex = std::nullopt;
    update();
  }
}

GraphicalWireSegment::~GraphicalWireSegment()
{
  if (auto* ds = qobject_cast<DiagramScene*>(scene()); ds && ds->isDraggingWire(this))
    ds->cancelWireDrag();
  if (!graphicalWire)
    return;

  // Cache the manager as removing the segment from the wire might trigger a clean-up
  auto* manager = graphicalWire->getManager();

  // Extract the segment from the wire so the manager sees the accurate segment count
  graphicalWire->removeSegment(this);

  if (manager)
    manager->removeSegment(this);
}

nlohmann::ordered_json GraphicalWireSegment::serialize() const
{
  nlohmann::ordered_json j;
  j["uiId"] = getUiId();

  // Persist scene coordinates; the loader reconstructs segments at the scene origin.
  auto jsonPoints = getScenePoints() | std::views::transform([](const QPointF& p) {
                      return nlohmann::ordered_json{{"x", p.x()}, {"y", p.y()}};
                    })
                    | std::ranges::to<std::vector>();

  j["points"] = jsonPoints;

  if (graphicalWire) {
    const auto& bus = graphicalWire->getBus();
    if (bus.size() > 0 && bus[0])
      j["wireId"] = bus[0]->getId();
  }

  return j;
}

}  // namespace SILICON::ui
