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

#include "graphicalIO.hpp"

#include <core/simulator.hpp>
#include <core/wireUtils.hpp>
#include <ui/circuit/diagram/scene/diagramScene.hpp>
#include <ui/shell/inputDialogUtils.hpp>
#include <ui/shell/theme.hpp>
#include <utils/num_formatting.hpp>

#include <QPainterPath>
#include <QPointer>
#include <QWidget>

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <utility>

namespace SILICON::ui {
using namespace SILICON::core;

namespace {

  class ClockWaveformPreview : public QWidget {
  public:
    ClockWaveformPreview(int highTime, int lowTime, bool initialHigh, QWidget* parent)
      : QWidget(parent), highTime(highTime), lowTime(lowTime), initialHigh(initialHigh)
    {
      setObjectName("clockWaveformPreview");
      setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
      setFixedHeight(6 * fontMetrics().height() + 48);
      setAccessibleName(tr("Clock waveform"));
      const auto description =
          tr("Two clock periods. HIGH for %1 simulation units, LOW for %2 simulation "
             "units. Starts %3.")
              .arg(highTime)
              .arg(lowTime)
              .arg(initialHigh ? tr("HIGH") : tr("LOW"));
      setAccessibleDescription(description);
      setToolTip(description);
    }

  protected:
    void paintEvent(QPaintEvent*) override
    {
      QPainter painter(this);
      painter.setRenderHint(QPainter::Antialiasing);
      painter.setPen(Qt::NoPen);
      painter.setBrush(ThemeEngine::getColor(theme::ColorToken::Surface));
      painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 6, 6);

      const qreal  lineHeight = fontMetrics().height();
      const QRectF chart(30, lineHeight + 24, width() - 44, 2 * lineHeight + 8);
      if (chart.width() <= 0)
        return;

      painter.setPen(ThemeEngine::getColor(theme::ColorToken::Ink));
      auto titleFont = font();
      titleFont.setBold(true);
      painter.setFont(titleFont);
      painter.drawText(QRectF(12, 8, width() - 24, lineHeight),
                       Qt::AlignLeft | Qt::AlignVCenter, tr("Waveform"));
      painter.setFont(font());

      painter.setPen(
          QPen(ThemeEngine::getColor(theme::ColorToken::Grid), 1, Qt::DashLine));
      painter.drawLine(chart.topLeft(), chart.topRight());
      painter.drawLine(chart.bottomLeft(), chart.bottomRight());
      for (int cycle = 0; cycle <= 2; ++cycle) {
        const qreal x = chart.left() + cycle * chart.width() / 2;
        painter.drawLine(QPointF(x, chart.top()), QPointF(x, chart.bottom() + 4));
      }

      const double period     = static_cast<double>(highTime) + lowTime;
      const double firstPhase = initialHigh ? highTime : lowTime;
      const qreal  startY     = initialHigh ? chart.top() : chart.bottom();
      const qreal  otherY     = initialHigh ? chart.bottom() : chart.top();
      QPainterPath trace;
      trace.moveTo(chart.left(), startY);
      for (int cycle = 0; cycle < 2; ++cycle) {
        const qreal edgeX =
            chart.left() + (cycle + firstPhase / period) * chart.width() / 2;
        const qreal endX = chart.left() + (cycle + 1) * chart.width() / 2;
        trace.lineTo(edgeX, startY);
        trace.lineTo(edgeX, otherY);
        trace.lineTo(endX, otherY);
        trace.lineTo(endX, startY);
      }
      painter.setPen(QPen(ThemeEngine::getColor(theme::ColorToken::Orange), 2));
      painter.setBrush(Qt::NoBrush);
      painter.drawPath(trace);

      painter.setPen(ThemeEngine::getColor(theme::ColorToken::Ink));
      painter.drawText(QRectF(8, chart.top() - lineHeight / 2, 14, lineHeight),
                       Qt::AlignCenter, "1");
      painter.drawText(QRectF(8, chart.bottom() - lineHeight / 2, 14, lineHeight),
                       Qt::AlignCenter, "0");
      for (int cycle = 0; cycle <= 2; ++cycle) {
        const qreal x = chart.left() + cycle * chart.width() / 2;
        painter.drawText(QRectF(x - 12, chart.bottom() + 8, 24, lineHeight),
                         Qt::AlignCenter,
                         cycle == 0   ? "0"
                         : cycle == 1 ? "T"
                                      : "2T");
      }
      painter.drawText(
          QRectF(12, height() - lineHeight - 8, width() - 24, lineHeight),
          Qt::AlignCenter,
          tr("T = %1 simulation units").arg(QString::number(period, 'f', 0)));
    }

  private:
    int  highTime;
    int  lowTime;
    bool initialHigh;
  };

  constexpr int              BUS_IO_MIN_WIDTH            = 8 * DiagramScene::GRID_SIZE;
  constexpr int              BUS_IO_HEIGHT               = 4 * DiagramScene::GRID_SIZE;
  constexpr int              BUS_IO_PORT_X               = 0;
  constexpr int              BUS_IO_PORT_Y               = 6 * DiagramScene::GRID_SIZE;
  constexpr int              BUS_IO_PADDING_X            = DiagramScene::GRID_SIZE;
  constexpr int              BUS_IO_VALUE_TEXT_GAP       = 8;
  constexpr int              MAX_INLINE_VALUE_CHARACTERS = 18;
  constexpr int              IO_PORT_EXTENSION           = 2 * DiagramScene::GRID_SIZE;
  constexpr int              CONSTANT_SIZE               = 4 * DiagramScene::GRID_SIZE;
  constexpr int              CONSTANT_PORT_EXTENSION     = 2 * DiagramScene::GRID_SIZE;
  constexpr std::string_view PORT_ORIENTATION_PROPERTY   = "portOrientation";
  constexpr std::string_view DEFAULT_PORT_ORIENTATION =
      portOrientationName(PortSide::DOWN);

  // Re-use static fonts to prevent allocations
  const QFont& getWidthFont()
  {
    static const QFont font("NovaMono", 8);
    return font;
  }

  QRectF busIoNameRect(const QRectF& shapeRect, const QString& name)
  {
    const QFontMetrics metrics(GraphicalIO::UI_FONT);
    const qreal        width =
        std::max<qreal>(shapeRect.width(), metrics.horizontalAdvance(name));
    const qreal height = metrics.height();
    return {shapeRect.right() - width, shapeRect.top() - height, width, height};
  }

  QRectF busIoNameRect(const QRectF& shapeRect, const QString& name, const bool below)
  {
    QRectF rect = busIoNameRect(shapeRect, name);
    if (below)
      rect.moveTop(shapeRect.bottom());
    return rect;
  }

  int snapBusIoWidthToGrid(const int width)
  {
    return std::max(BUS_IO_MIN_WIDTH, ((width + 2 * DiagramScene::GRID_SIZE - 1)
                                       / (2 * DiagramScene::GRID_SIZE))
                                          * (2 * DiagramScene::GRID_SIZE));
  }

  int normalizedBusSize(const int size)
  {
    return std::clamp(size, 1,
                      static_cast<int>(std::numeric_limits<unsigned short>::max()));
  }

  QString compactValueText(QString value)
  {
    if (value.size() <= MAX_INLINE_VALUE_CHARACTERS)
      return value;
    return value.left(9) + QStringLiteral("…") + value.right(8);
  }

  QString compactValueText(const BusValue& value, const BusValueFormat format,
                           const std::size_t fixedWidth = 0)
  {
    return compactValueText(
        QString::fromStdString(formatValue(value, format, fixedWidth)));
  }

  bool isInteractiveSimulation(const GraphicalItem* item)
  {
    const auto* diagramScene =
        dynamic_cast<const DiagramScene*>(item ? item->scene() : nullptr);
    return diagramScene
           && diagramScene->getInteractionMode()
                  == DiagramScene::InteractionMode::SIMULATION_MODE;
  }

  enum class BusIoKind { Input, Output };

  enum class IoPortOrientation { Up, Down, Left, Right };

  class BusIoShape : public QGraphicsItem {
  public:
    BusIoShape(BusIoKind kind, unsigned int busWidth, QGraphicsItem* parent = nullptr)
      : QGraphicsItem(parent), kind(kind), busWidth(busWidth)
    {
      updateLayoutCache();  // Initial cache generation
    }

    QRectF boundingRect() const override
    {
      // Zero-cost geometric return - no text allocation!
      return {-cachedWidth / 2.0, 0, cachedWidth, BUS_IO_HEIGHT};
    }

    void setBusWidth(const unsigned int width)
    {
      if (busWidth == width)
        return;
      prepareGeometryChange();
      busWidth = width;
      updateLayoutCache();  // Calculate width ONLY when width actually changes
      update();
    }

    void setValueText(QString text)
    {
      if (valueText == text)
        return;
      valueText = std::move(text);
      update();
    }

    void setDisplayState(const State state)
    {
      displayState = state;
      update();
    }

    void paint(QPainter* painter, const QStyleOptionGraphicsItem* /*option*/,
               QWidget* /*widget*/) override
    {
      const QColor ink = ThemeEngine::getColor(theme::ColorToken::Ink);

      painter->setRenderHint(QPainter::Antialiasing, false);
      painter->setPen(QPen(ink, 3));
      painter->setBrush(backgroundColor());
      const QRectF body = boundingRect().adjusted(1.5, 1.5, -1.5, -1.5);
      painter->drawRect(body);

      painter->setPen(ink);
      painter->setFont(GraphicalIO::UI_FONT);
      painter->drawText(QRectF(body.left() + BUS_IO_PADDING_X, 3,
                               body.width() - 2 * BUS_IO_PADDING_X - cachedWidthTextWidth
                                   - BUS_IO_VALUE_TEXT_GAP,
                               34),
                        Qt::AlignCenter, valueText);

      painter->setFont(getWidthFont());
      painter->drawText(QRectF(body.right() - BUS_IO_PADDING_X - cachedWidthTextWidth, 3,
                               cachedWidthTextWidth, 16),
                        Qt::AlignCenter, cachedWidthText);
    }

  private:
    void updateLayoutCache()
    {
      const QFontMetrics valueMetrics(GraphicalIO::UI_FONT);
      const QFontMetrics widthMetrics(getWidthFont());

      cachedWidthText      = QString("[%1]").arg(busWidth);
      cachedWidthTextWidth = widthMetrics.horizontalAdvance(cachedWidthText);

      const QString largestKnown =
          busWidth <= 64
              ? compactValueText(maxValueForBusWidth(busWidth), BusValueFormat::Hex)
              : QStringLiteral("0xFFFFFFFF…FFFFFFFF");
      const QString unknownBits(static_cast<int>(std::min<unsigned int>(busWidth, 8)),
                                QLatin1Char(stateToChar(State::UNKNOWN)));

      int maxAdvance = valueMetrics.horizontalAdvance(largestKnown);
      for (const QString& candidate :
           {unknownBits, QStringLiteral("ERR"), QStringLiteral("BUS")}) {
        maxAdvance = std::max(maxAdvance, valueMetrics.horizontalAdvance(candidate));
      }

      const int contentWidth = 2 * BUS_IO_PADDING_X + maxAdvance + BUS_IO_VALUE_TEXT_GAP
                               + cachedWidthTextWidth;
      cachedWidth = snapBusIoWidthToGrid(contentWidth);
    }

    QColor backgroundColor() const
    {
      if (kind == BusIoKind::Input)
        return ThemeEngine::getColor(theme::ColorToken::Internal);

      switch (displayState) {
        case State::HIGH: return ThemeEngine::getColor(theme::ColorToken::Blue);
        case State::LOW: return ThemeEngine::getColor(theme::ColorToken::SignalLow);
        case State::HIGH_IMPEDANCE: return ThemeEngine::getColor(theme::ColorToken::Grey);
        case State::UNKNOWN: return ThemeEngine::getColor(theme::ColorToken::Violet);
        case State::ERROR: return ThemeEngine::getColor(theme::ColorToken::Error);
      }
      return ThemeEngine::getColor(theme::ColorToken::Violet);
    }

    BusIoKind    kind;
    unsigned int busWidth     = 1;
    QString      valueText    = "0x0";
    State        displayState = State::UNKNOWN;

    // Cached dimension metrics
    qreal   cachedWidth = BUS_IO_MIN_WIDTH;
    QString cachedWidthText;
    int     cachedWidthTextWidth = 0;
  };

  class ConstantShape : public QGraphicsItem {
  public:
    QRectF boundingRect() const override
    {
      return {0, 0, static_cast<qreal>(cachedWidth), static_cast<qreal>(CONSTANT_SIZE)};
    }

    void setValue(QString newValue)
    {
      if (value == newValue)
        return;
      prepareGeometryChange();
      value                  = std::move(newValue);
      const QString label    = displayValue();
      const int contentWidth = QFontMetrics(GraphicalIO::UI_FONT).horizontalAdvance(label)
                               + 2 * DiagramScene::GRID_SIZE;
      cachedWidth =
          std::max(CONSTANT_SIZE, ((contentWidth + 2 * DiagramScene::GRID_SIZE - 1)
                                   / (2 * DiagramScene::GRID_SIZE))
                                      * (2 * DiagramScene::GRID_SIZE));
      update();
    }

    void paint(QPainter* painter, const QStyleOptionGraphicsItem* /*option*/,
               QWidget* /*widget*/) override
    {
      const QColor ink = ThemeEngine::getColor(theme::ColorToken::Ink);

      painter->setRenderHint(QPainter::Antialiasing, false);
      painter->setPen(QPen(ink, 3));
      painter->setBrush(ThemeEngine::getColor(theme::ColorToken::Internal));
      painter->drawRect(boundingRect().adjusted(1.5, 1.5, -1.5, -1.5));

      painter->setPen(ink);
      painter->setFont(GraphicalIO::UI_FONT);
      painter->drawText(boundingRect(), Qt::AlignCenter, displayValue());
    }

  private:
    [[nodiscard]] QString displayValue() const
    {
      return (value.size() > 1 ? QStringLiteral("0b") : QString()) + value.toUpper();
    }

    QString value       = QStringLiteral("0");
    int     cachedWidth = CONSTANT_SIZE;
  };

  ConstantShape* getConstantShape(QGraphicsItem* itemShape, const char* context)
  {
    auto* shape = dynamic_cast<ConstantShape*>(itemShape);
    Q_ASSERT_X(shape != nullptr, context, "Constant item is missing its ConstantShape");
    return shape;
  }

  BusIoShape* getBusIoShape(QGraphicsItem* itemShape, const char* context)
  {
    auto* shape = dynamic_cast<BusIoShape*>(itemShape);
    Q_ASSERT_X(shape != nullptr, context, "Bus IO item is missing its BusIoShape");
    return shape;
  }

  QRectF busIoNamedBounds(QGraphicsItem* itemShape, const QString& name,
                          const QRectF& fallbackRect, const bool nameBelow)
  {
    if (name.isEmpty())
      return fallbackRect;

    const auto* shape = getBusIoShape(itemShape, "busIoNamedBounds");
    if (!shape)
      return fallbackRect;

    return fallbackRect.united(busIoNameRect(shape->boundingRect(), name, nameBelow));
  }

  IoPortOrientation parsePortOrientation(const std::string_view orientation)
  {
    if (orientation == portOrientationName(PortSide::UP))
      return IoPortOrientation::Up;
    if (orientation == portOrientationName(PortSide::LEFT))
      return IoPortOrientation::Left;
    if (orientation == portOrientationName(PortSide::RIGHT))
      return IoPortOrientation::Right;
    return IoPortOrientation::Down;
  }

  bool portNameBelongsBelowShape(const std::string_view orientation)
  {
    return parsePortOrientation(orientation) == IoPortOrientation::Up;
  }

  std::string currentPortOrientation(const Component_ptr& component)
  {
    if (!component)
      return std::string(DEFAULT_PORT_ORIENTATION);

    return component->getPropertyValue<std::string>(PORT_ORIENTATION_PROPERTY)
        .value_or(std::string(DEFAULT_PORT_ORIENTATION));
  }

  QPoint ioPortPosition(const QRectF& shapeRect, const IoPortOrientation orientation)
  {
    const int centerX = DiagramScene::snapToGrid(shapeRect.center().x());
    const int centerY = DiagramScene::snapToGrid(shapeRect.center().y());

    switch (orientation) {
      case IoPortOrientation::Up:
        return {centerX, DiagramScene::snapToGrid(shapeRect.top() - IO_PORT_EXTENSION)};
      case IoPortOrientation::Down:
        return {centerX,
                DiagramScene::snapToGrid(shapeRect.bottom() + IO_PORT_EXTENSION)};
      case IoPortOrientation::Left:
        return {DiagramScene::snapToGrid(shapeRect.left() - IO_PORT_EXTENSION), centerY};
      case IoPortOrientation::Right:
        return {DiagramScene::snapToGrid(shapeRect.right() + IO_PORT_EXTENSION), centerY};
    }
    std::unreachable();
  }
}  // namespace

// --- Constant
// -------------------------------------------------------------------------

GraphicalClock::GraphicalClock(QGraphicsItem* parent)
  : GraphicalIO(ItemCategory::Input, std::make_shared<Clock>(std::make_shared<Wire>()),
                new ThemedSvgItem(getOffShapePath()), parent)
{
  isEditable = true;
  setPorts({}, {{"clk", QPoint(80, 20)}});
  installPortOrientationCallback();
  installNameCallback();
  applyStartValue();
}

std::vector<std::string> GraphicalClock::propertyDisplayOrder() const
{
  return {"name",    "portOrientation", "initialHigh", "highTime",
          "lowTime", "period",          "dutyCycle"};
}

QWidget* GraphicalClock::createPropertyPreview(QWidget* parent) const
{
  return new ClockWaveformPreview(std::get<int>(*getProperty("highTime")),
                                  std::get<int>(*getProperty("lowTime")),
                                  std::get<bool>(*getProperty("initialHigh")), parent);
}

std::vector<NumericPropertyParameter> GraphicalClock::propertyParameters() const
{
  const double     high        = std::get<int>(*getProperty("highTime"));
  const double     low         = std::get<int>(*getProperty("lowTime"));
  constexpr double maxDuration = std::numeric_limits<int>::max();
  return {{"period",
           tr("Period"),
           tr("Period in simulation units. Preserves the duty ratio and rounds "
              "durations to whole simulation units."),
           high + low,
           2.0,
           2.0 * maxDuration,
           0,
           {}},
          {"dutyCycle", tr("Duty cycle"),
           tr("Percentage of the period spent HIGH. Preserves the period and "
              "rounds durations to whole simulation units; HIGH and LOW must "
              "each last at least one unit."),
           100.0 * high / (high + low), 0.0, 100.0, 2, tr(" %")}};
}

PropertyMap GraphicalClock::parameterChanges(std::string_view key, double value) const
{
  if (key != "period" && key != "dutyCycle")
    return GraphicalIO::parameterChanges(key, value);

  const double     high          = std::get<int>(*getProperty("highTime"));
  const double     low           = std::get<int>(*getProperty("lowTime"));
  constexpr double maxDuration   = std::numeric_limits<int>::max();
  const bool       editingPeriod = key == "period";
  if (!std::isfinite(value)
      || (editingPeriod ? value < 2.0 || value > 2.0 * maxDuration
                        : value < 0.0 || value > 100.0))
    throw std::invalid_argument("Clock parameter is outside its allowed range");

  // Keep the stored schema and simulator's integer durations unchanged.
  const double period = editingPeriod ? std::round(value) : high + low;
  const double ratio  = editingPeriod ? high / (high + low) : value / 100.0;
  const double newHigh =
      std::clamp(std::round(period * ratio), std::max(1.0, period - maxDuration),
                 std::min(maxDuration, period - 1.0));
  return {{"highTime", static_cast<int>(newHigh)},
          {"lowTime", static_cast<int>(period - newHigh)}};
}

void GraphicalClock::installNameCallback()
{
  QPointer<GraphicalClock> safeThis(this);
  std::weak_ptr<Component> boundComponent = associatedComponent;
  associatedComponent->setPropertyCallback(
      "name", [safeThis, boundComponent](const PropertyValue& value) {
        if (safeThis && safeThis->getComponent() == boundComponent.lock())
          safeThis->prepareSceneBoundsChange();
        return value;
      });
}

void GraphicalClock::setComponent(const Component_ptr& component)
{
  GraphicalIO::setComponent(component);
  installNameCallback();
}

void GraphicalClock::applyStartValue()
{
  const auto initialHigh = associatedComponent->getPropertyValue<bool>("initialHigh");
  const auto state       = initialHigh.value_or(false) ? State::HIGH : State::LOW;
  setState(state);

  for (auto bus : associatedComponent->getOutputs())
    (void)bus.forceSetCurrentValue({state}, associatedComponent->weak_from_this());
}

void GraphicalClock::resetSimulationState()
{
  applyStartValue();
}

void GraphicalClock::setState(const State state)
{
  if (skinState == state)
    return;

  skinState = state;
  setItemShape(new ThemedSvgItem((skinState == State::HIGH) ? getOnShapePath()
                                                            : getOffShapePath()));
}

void GraphicalClock::paint(QPainter* painter, const QStyleOptionGraphicsItem* option,
                           QWidget* widget)
{
  painter->setFont(UI_FONT);
  const auto name = getComponentName();
  if (!name.isEmpty())
    painter->drawText(componentNameRect(name), Qt::AlignLeft | Qt::AlignVCenter, name);
  GraphicalLogicComponent::paint(painter, option, widget);
}

QRectF GraphicalClock::boundingRect() const
{
  return GraphicalLogicComponent::boundingRect().united(
      componentNameRect(getComponentName()));
}

GraphicalConstant::GraphicalConstant(QGraphicsItem* parent)
  : GraphicalLogicComponent(std::make_shared<ConstantComponent>(std::make_shared<Wire>(),
                                                                BusValue{State::LOW}),
                            new ConstantShape(), parent)
{
  isEditable = true;
  setupCallbacks();
  updateLayout();
}

void GraphicalConstant::setupCallbacks()
{
  if (!associatedComponent)
    return;

  QPointer<GraphicalConstant> safeThis(this);
  std::weak_ptr<Component>    boundComponent = associatedComponent;
  associatedComponent->setPropertyCallback(
      "value", [safeThis, boundComponent](const PropertyValue& value) {
        auto       component = boundComponent.lock();
        auto*      constant  = dynamic_cast<ConstantComponent*>(component.get());
        const auto applied   = constant ? constant->setValue(std::get<BusValue>(value))
                                        : std::get<BusValue>(value);
        if (safeThis && safeThis->getComponent() == component)
          safeThis->updateLayout(applied);
        return applied;
      });

  associatedComponent->setPropertyCallback(
      "size", [safeThis, boundComponent](const PropertyValue& value) {
        auto      component = boundComponent.lock();
        auto*     constant  = dynamic_cast<ConstantComponent*>(component.get());
        const int applied =
            constant ? constant->setSize(std::get<int>(value)) : std::get<int>(value);
        if (safeThis && safeThis->getComponent() == component)
          safeThis->updateLayout();
        return applied;
      });
}

void GraphicalConstant::updateLayout()
{
  if (!associatedComponent)
    return;

  const auto value = associatedComponent->getPropertyValue<BusValue>("value").value_or(
      BusValue{State::UNKNOWN});
  updateLayout(value);
}

void GraphicalConstant::updateLayout(const BusValue& value)
{
  auto* shape = getConstantShape(getItemShape(), "GraphicalConstant::updateLayout");
  if (!shape)
    return;

  prepareGeometryChange();
  shape->setValue(compactValueText(value, BusValueFormat::Raw));
  const QRectF bounds = shape->boundingRect();
  setPorts({}, {PortPair{
                   "o", QPoint(static_cast<int>(bounds.right()) + CONSTANT_PORT_EXTENSION,
                               static_cast<int>(bounds.center().y()))}});
}

void GraphicalConstant::setComponent(const Component_ptr& component)
{
  GraphicalLogicComponent::setComponent(component);
  setupCallbacks();
  updateLayout();
}

GraphicalIO::GraphicalIO(ItemCategory category, const Component_ptr& component,
                         QGraphicsItem* shape, QGraphicsItem* parent, bool scanShape)
  : GraphicalLogicComponent(category | ItemCategory::IO, component, shape, parent,
                            scanShape)
{
}

QString GraphicalIO::getComponentName() const
{
  const auto nameProperty = getComponent()->getProperty("name");
  if (nameProperty.has_value()) {
    if (const auto* name = std::get_if<std::string>(&*nameProperty)) {
      return QString::fromStdString(*name);
    }
  }
  return {};
}

void GraphicalIO::installPortOrientationCallback()
{
  if (!associatedComponent
      || !associatedComponent->getProperty(PORT_ORIENTATION_PROPERTY))
    return;

  QPointer<GraphicalIO>    safeThis(this);
  std::weak_ptr<Component> boundComponent = associatedComponent;

  associatedComponent->setPropertyCallback(
      PORT_ORIENTATION_PROPERTY, [safeThis, boundComponent](const PropertyValue& value) {
        auto component = boundComponent.lock();
        if (safeThis && safeThis->getComponent() == component) {
          safeThis->prepareGeometryChange();
          if (const auto* orientation = std::get_if<std::string>(&value))
            safeThis->updatePortOrientation(*orientation);
        }
        return value;
      });
}

void GraphicalIO::updatePortOrientation()
{
  if (!associatedComponent || !getItemShape())
    return;

  updatePortOrientation(currentPortOrientation(associatedComponent));
}

void GraphicalIO::updatePortOrientation(const std::string_view orientation)
{
  if (!associatedComponent || !getItemShape())
    return;

  const QPoint position =
      ioPortPosition(getItemShape()->boundingRect(), parsePortOrientation(orientation));

  if (!associatedComponent->getInputs().empty()) {
    const QString name =
        inputPorts.empty() ? QStringLiteral("in") : inputPorts.front()->getName();
    GraphicalLogicComponent::setPorts({PortPair{name, position}}, {});
  } else if (!associatedComponent->getOutputs().empty()) {
    const QString name =
        outputPorts.empty() ? QStringLiteral("o") : outputPorts.front()->getName();
    GraphicalLogicComponent::setPorts({}, {PortPair{name, position}});
  }
  update();
}

bool GraphicalIO::isPortOrientationUp() const
{
  if (!associatedComponent)
    return false;

  return portNameBelongsBelowShape(currentPortOrientation(associatedComponent));
}

QRectF GraphicalIO::componentNameRect(const QString& name) const
{
  if (!getItemShape() || name.isEmpty())
    return {};

  const QRectF       shapeRect = getItemShape()->boundingRect();
  const QFontMetrics metrics(UI_FONT);
  const qreal width = std::max<qreal>(shapeRect.width(), metrics.horizontalAdvance(name));
  const qreal height = metrics.height();
  const qreal x      = shapeRect.left();
  const qreal y = isPortOrientationUp() ? shapeRect.bottom() : shapeRect.top() - height;
  return {x, y, width, height};
}

QPoint GraphicalIO::portPositionFor(const PortSide side) const
{
  if (!getItemShape())
    return {};
  return ioPortPosition(getItemShape()->boundingRect(),
                        parsePortOrientation(portOrientationName(side)));
}

QRectF GraphicalIO::collisionRectForPortSide(const PortSide side) const
{
  if (!getItemShape())
    return {};
  const QPoint portPosition = portPositionFor(side);
  return getItemShape()->boundingRect().united(
      QRectF(portPosition - QPoint(1, 1), QSize(2, 2)));
}

void GraphicalIO::setPortOrientation(const PortSide side)
{
  if (!associatedComponent)
    return;
  associatedComponent->setPropertyValue(PORT_ORIENTATION_PROPERTY,
                                        std::string(portOrientationName(side)));
}

void GraphicalIO::setComponent(const Component_ptr& component)
{
  GraphicalLogicComponent::setComponent(component);
  installPortOrientationCallback();
  updatePortOrientation();
}

// --- Graphical Input Single
// -------------------------------------------------------------

GraphicalInput::GraphicalInput(QGraphicsItem* parent)
  : GraphicalIO(ItemCategory::Input, std::make_shared<DummyInputComponent>(Bus(1), "in"),
                new ThemedSvgItem(":/other_components/input_off.svg"), parent)
{
  isEditable = false;
  GraphicalLogicComponent::setPorts({}, {PortPair{"o", QPoint(20, 60)}});
  installPortOrientationCallback();

  associatedComponent->setPropertyCallback("name", [this](const PropertyValue& value) {
    prepareGeometryChange();
    return value;
  });

  GraphicalInput::applyStartValue();
}

void GraphicalInput::toggle()
{
  setState(!skinState);
}

void GraphicalInput::setState(State state)
{
  skinState = state;
  setItemShape(new ThemedSvgItem((skinState == State::HIGH) ? getOnShapePath()
                                                            : getOffShapePath()));

  const auto targetBus = getComponent()->getOutputs()[0];
  if (!isInteractiveSimulation(this)) {
    if (auto* input = dynamic_cast<DummyInputComponent*>(getComponent().get()))
      input->setState(state);
  }

  emit inputToggled(targetBus, BusValue{state}, getComponent()->weak_from_this());
}

void GraphicalInput::handleSimulationClick()
{
  toggle();
}

void GraphicalInput::applyStartValue()
{
  const auto startValue = getComponent()
                              ->getPropertyValue<BusValue>("startValue")
                              .value_or(BusValue{State::LOW});
  skinState = startValue.empty() ? State::LOW : startValue.front();
  setItemShape(new ThemedSvgItem((skinState == State::HIGH) ? getOnShapePath()
                                                            : getOffShapePath()));

  if (auto* input = dynamic_cast<DummyInputComponent*>(getComponent().get()))
    input->setState(skinState);
}

void GraphicalInput::resetSimulationState()
{
  applyStartValue();
}

void GraphicalInput::paint(QPainter* painter, const QStyleOptionGraphicsItem* option,
                           QWidget* widget)
{
  painter->setFont(UI_FONT);
  const QString name = getComponentName();
  if (!name.isEmpty()) {
    painter->drawText(componentNameRect(name), Qt::AlignLeft | Qt::AlignVCenter, name);
  }
  GraphicalLogicComponent::paint(painter, option, widget);
}

QRectF GraphicalInput::boundingRect() const
{
  auto rect = GraphicalLogicComponent::boundingRect();
  return rect.united(componentNameRect(getComponentName()));
}

State GraphicalInput::getState() const
{
  return getComponent()->getOutputs()[0][0]->getCurrentState();
}

// --- Graphical Bus Input ---------------------------------------------------------------

GraphicalBusInput::GraphicalBusInput(QGraphicsItem* parent)
  : GraphicalIO(ItemCategory::Input,
                std::make_shared<DummyBusInputComponent>(Bus(8), "bus_in"),
                new BusIoShape(BusIoKind::Input, 8), parent)
{
  isEditable = false;
  GraphicalLogicComponent::setPorts(
      {}, {PortPair{"bus", QPoint(BUS_IO_PORT_X, BUS_IO_PORT_Y)}});
  installPortOrientationCallback();
  installPropertyCallbacks();
  GraphicalBusInput::applyStartValue();
  refreshFromComponent();
}

void GraphicalBusInput::installPropertyCallbacks()
{
  if (!associatedComponent)
    return;

  // safeThis guards the QGraphicsObject (this) lifetime: property callbacks may
  // fire after the graphical item has been deleted, so we must check it before use.
  QPointer<GraphicalBusInput> safeThis(this);
  // boundComponent is a weak_ptr to the very same Component returned by
  // getComponent(). It guards the component's lifetime independently and lets us
  // detect whether the item's component was replaced between install and invocation.
  std::weak_ptr<Component> boundComponent = associatedComponent;

  associatedComponent->setPropertyCallback("name",
                                           [safeThis](const PropertyValue& value) {
                                             if (safeThis)
                                               safeThis->prepareGeometryChange();
                                             return value;
                                           });

  associatedComponent->setPropertyCallback(
      "size", [safeThis, boundComponent](const PropertyValue& value) {
        const int normalizedSize = normalizedBusSize(std::get<int>(value));
        auto      component      = boundComponent.lock();
        if (auto* busInput = dynamic_cast<DummyBusInputComponent*>(component.get()))
          busInput->setSize(normalizedSize);
        // safeThis->getComponent() and component point at the same object; the
        // equality check confirms the item's component was not swapped out, and
        // safeThis ensures the item itself is still alive before we touch it.
        if (safeThis && safeThis->getComponent() == component)
          safeThis->setValue(safeThis->currentValue);
        return normalizedSize;
      });

  associatedComponent->setPropertyCallback(
      "startValue", [safeThis, boundComponent](const PropertyValue& value) {
        const auto requestedValue = std::get<BusValue>(value);
        const auto component      = boundComponent.lock();
        const auto outputs =
            component ? component->getOutputs() : decltype(component->getOutputs()){};
        const auto width = outputs.empty() ? 1 : outputs[0].size();
        if (requestedValue.empty() || std::ranges::contains(requestedValue, State::ERROR))
          throw std::invalid_argument("Bus input values must not contain ERROR");
        const State extension =
            requestedValue.size() == 1
                    && (requestedValue.front() == State::UNKNOWN
                        || requestedValue.front() == State::HIGH_IMPEDANCE)
                ? requestedValue.front()
                : State::LOW;
        const auto newValue =
            SILICON::wireUtils::normalizeBusValue(requestedValue, width, extension);

        // See the "size" callback above: safeThis guards the item, and the
        // equality check confirms the item still owns this same component.
        if (safeThis && safeThis->getComponent() == component)
          safeThis->setValue(newValue);
        return newValue;
      });
}

void GraphicalBusInput::setComponent(const Component_ptr& component)
{
  GraphicalIO::setComponent(component);
  installPropertyCallbacks();
  refreshFromComponent();
  updatePortOrientation();
}

void GraphicalBusInput::setValue(const BusValue& value)
{
  const auto outputs = getComponent()->getOutputs();
  if (outputs.empty())
    return;

  const auto width = outputs[0].size();
  if (value.empty() || std::ranges::contains(value, State::ERROR))
    throw std::invalid_argument("Bus input values must not contain ERROR");
  const State extension = value.size() == 1
                                  && (value.front() == State::UNKNOWN
                                      || value.front() == State::HIGH_IMPEDANCE)
                              ? value.front()
                              : State::LOW;
  currentValue          = SILICON::wireUtils::normalizeBusValue(value, width, extension);

  if (auto* shape = getBusIoShape(getItemShape(), "GraphicalBusInput::setValue")) {
    shape->setBusWidth(static_cast<unsigned int>(width));
    shape->setValueText(compactValueText(currentValue, SILICON::core::BusValueFormat::Hex,
                                         (width + 3) / 4));
  }

  if (!isInteractiveSimulation(this))
    propagateCurrentValue();
  emit inputToggled(getComponent()->getOutputs()[0], currentValue,
                    getComponent()->weak_from_this());
}

void GraphicalBusInput::propagateCurrentValue()
{
  if (auto* busInput = dynamic_cast<DummyBusInputComponent*>(getComponent().get())) {
    busInput->setBusValue(currentValue);
  }
}

void GraphicalBusInput::editValue()
{
  const auto outputs = getComponent()->getOutputs();
  if (outputs.empty())
    return;

  const size_t  width = outputs[0].size();
  const QString prompt =
      QString("Set %1-bit bus value (decimal, 0x..., or 0b...)").arg(width);

  const QPointer<GraphicalBusInput> safeThis(this);
  SILICON::ui::inputDialog::getText(
      SILICON::ui::inputDialog::parentWidgetForGraphicsItem(this), "Bus Input", prompt,
      QString::fromStdString(SILICON::core::formatValue(
          currentValue, SILICON::core::BusValueFormat::Hex, (width + 3) / 4)),
      [safeThis, width](const QString& text) {
        if (!safeThis)
          return;

        const auto parsed = SILICON::core::valueFromStr(text.toStdString());
        if (parsed.format == SILICON::core::BusValueFormat::Unknown
            || std::ranges::contains(parsed.value, State::ERROR))
          return;

        const auto resized = SILICON::core::resizeParsedValue(parsed, width);
        if (!resized) {
          SILICON::ui::inputDialog::warning(
              SILICON::ui::inputDialog::parentWidgetForGraphicsItem(safeThis.data()),
              "Bus Input", "The value does not fit in the bus width.");
          return;
        }
        safeThis->setValue(*resized);
      });
}

void GraphicalBusInput::handleSimulationClick()
{
  editValue();
}

void GraphicalBusInput::applyStartValue()
{
  const auto startValue = getComponent()
                              ->getPropertyValue<BusValue>("startValue")
                              .value_or(BusValue{State::LOW});
  const auto outputs = getComponent()->getOutputs();
  if (outputs.empty())
    return;

  const auto width = outputs[0].size();
  currentValue     = SILICON::wireUtils::normalizeBusValue(startValue, width);

  if (auto* shape = getBusIoShape(getItemShape(), "GraphicalBusInput::applyStartValue")) {
    shape->setBusWidth(static_cast<unsigned int>(width));
    shape->setValueText(compactValueText(currentValue, SILICON::core::BusValueFormat::Hex,
                                         (width + 3) / 4));
  }

  propagateCurrentValue();
}

void GraphicalBusInput::resetSimulationState()
{
  applyStartValue();
}

void GraphicalBusInput::refreshFromComponent()
{
  if (!getComponent() || getComponent()->getOutputs().empty())
    return;

  const auto width = getComponent()->getOutputs()[0].size();
  if (auto* shape =
          getBusIoShape(getItemShape(), "GraphicalBusInput::refreshFromComponent")) {
    shape->setBusWidth(static_cast<unsigned int>(width));
    shape->setValueText(compactValueText(currentValue, SILICON::core::BusValueFormat::Hex,
                                         (width + 3) / 4));
  }
}

void GraphicalBusInput::paint(QPainter* painter, const QStyleOptionGraphicsItem* option,
                              QWidget* widget)
{
  painter->setFont(UI_FONT);
  const QString name = getComponentName();
  if (!name.isEmpty()) {
    if (const auto* shape = getBusIoShape(getItemShape(), "GraphicalBusInput::paint")) {
      painter->drawText(busIoNameRect(shape->boundingRect(), name, isPortOrientationUp()),
                        Qt::AlignRight | Qt::AlignVCenter, name);
    }
  }
  GraphicalLogicComponent::paint(painter, option, widget);
}

QRectF GraphicalBusInput::boundingRect() const
{
  return busIoNamedBounds(getItemShape(), getComponentName(),
                          GraphicalLogicComponent::boundingRect(), isPortOrientationUp());
}

// --- Graphical Output
// ------------------------------------------------------------------

GraphicalOutputSingle::GraphicalOutputSingle(QGraphicsItem* parent)
  : GraphicalIO(ItemCategory::Output,
                std::make_shared<DummyOutputComponent>(Bus(1), "out"),
                new ThemedSvgItem(":/other_components/output_unknown.svg"), parent)
{
  isEditable = false;
  GraphicalLogicComponent::setPorts({PortPair{"in", QPoint(20, 60)}}, {});
  installPortOrientationCallback();

  associatedComponent->setPropertyCallback("name", [this](const PropertyValue& value) {
    prepareGeometryChange();
    return value;
  });
}

void GraphicalOutputSingle::setState(State state)
{
  QString shapePath = getOffShapePath();
  if (state == State::HIGH)
    shapePath = getOnShapePath();
  else if (state == State::UNKNOWN)
    shapePath = getUnknownShapePath();

  if (state == State::HIGH_IMPEDANCE)
    shapePath = ":/other_components/output_z.svg";
  setItemShape(new ThemedSvgItem(shapePath));
  setToolTip(QString(QChar(stateToChar(state))));
}

void GraphicalOutputSingle::applyStartValue()
{
  resetSimulationState();
}

void GraphicalOutputSingle::resetSimulationState()
{
  setState(State::UNKNOWN);
}

void GraphicalOutputSingle::paint(QPainter*                       painter,
                                  const QStyleOptionGraphicsItem* option, QWidget* widget)
{
  painter->setFont(UI_FONT);
  const QString name = getComponentName();
  if (!name.isEmpty()) {
    painter->drawText(componentNameRect(name), Qt::AlignLeft | Qt::AlignVCenter, name);
  }
  GraphicalLogicComponent::paint(painter, option, widget);
}

QRectF GraphicalOutputSingle::boundingRect() const
{
  auto rect = GraphicalLogicComponent::boundingRect();
  return rect.united(componentNameRect(getComponentName()));
}

// --- Graphical Bus Output --------------------------------------------------------------

GraphicalBusOutput::GraphicalBusOutput(QGraphicsItem* parent)
  : GraphicalIO(ItemCategory::Output,
                std::make_shared<DummyBusOutputComponent>(Bus(8), "bus_out"),
                new BusIoShape(BusIoKind::Output, 8), parent)
{
  isEditable = false;
  GraphicalLogicComponent::setPorts(
      {PortPair{"bus", QPoint(BUS_IO_PORT_X, BUS_IO_PORT_Y)}}, {});
  installPortOrientationCallback();
  installPropertyCallbacks();
  refreshFromComponent();
}

void GraphicalBusOutput::installPropertyCallbacks()
{
  if (!associatedComponent)
    return;

  QPointer<GraphicalBusOutput> safeThis(this);
  std::weak_ptr<Component>     boundComponent = associatedComponent;

  associatedComponent->setPropertyCallback("name",
                                           [safeThis](const PropertyValue& value) {
                                             if (safeThis)
                                               safeThis->prepareGeometryChange();
                                             return value;
                                           });

  associatedComponent->setPropertyCallback(
      "size", [safeThis, boundComponent](const PropertyValue& value) {
        const int normalizedSize = normalizedBusSize(std::get<int>(value));
        auto      component      = boundComponent.lock();
        if (auto* busOutput = dynamic_cast<DummyBusOutputComponent*>(component.get()))
          busOutput->setSize(normalizedSize);
        if (safeThis && safeThis->getComponent() == component)
          safeThis->refreshFromComponent();
        return normalizedSize;
      });
}

void GraphicalBusOutput::setComponent(const Component_ptr& component)
{
  GraphicalIO::setComponent(component);
  installPropertyCallbacks();
  refreshFromComponent();
  updatePortOrientation();
}

void GraphicalBusOutput::setBusState(const Bus& bus)
{
  if (auto* shape = getBusIoShape(getItemShape(), "GraphicalBusOutput::setBusState")) {
    shape->setBusWidth(static_cast<unsigned int>(bus.size()));

    if (bus.isInErrorState()) {
      shape->setDisplayState(State::ERROR);
      shape->setValueText("ERR");
    } else if (bus.hasUnknowns()) {
      shape->setDisplayState(std::ranges::contains(bus.getCurrentValue(), State::UNKNOWN)
                                 ? State::UNKNOWN
                                 : State::HIGH_IMPEDANCE);
      shape->setValueText(
          compactValueText(bus.getCurrentValue(), SILICON::core::BusValueFormat::Raw));
    } else {
      const auto value   = bus.getCurrentValue();
      const bool anyHigh = std::ranges::contains(value, State::HIGH);
      shape->setDisplayState(anyHigh ? State::HIGH : State::LOW);
      shape->setValueText(compactValueText(value, SILICON::core::BusValueFormat::Hex,
                                           (bus.size() + 3) / 4));
    }
  }
}

void GraphicalBusOutput::refreshFromComponent()
{
  if (!getComponent() || getComponent()->getInputs().empty())
    return;
  setBusState(getComponent()->getInputs()[0]);
}

void GraphicalBusOutput::applyStartValue()
{
  resetSimulationState();
}

void GraphicalBusOutput::resetSimulationState()
{
  if (auto* shape =
          getBusIoShape(getItemShape(), "GraphicalBusOutput::resetSimulationState")) {
    const auto width =
        (!getComponent() || getComponent()->getInputs().empty())
            ? 1U
            : static_cast<unsigned int>(getComponent()->getInputs()[0].size());
    shape->setBusWidth(width);
    shape->setDisplayState(State::UNKNOWN);
    shape->setValueText(
        compactValueText(QString(width, QChar(stateToChar(State::UNKNOWN)))));
  }
}

void GraphicalBusOutput::paint(QPainter* painter, const QStyleOptionGraphicsItem* option,
                               QWidget* widget)
{
  painter->setFont(UI_FONT);
  const QString name = getComponentName();
  if (!name.isEmpty()) {
    if (const auto* shape = getBusIoShape(getItemShape(), "GraphicalBusOutput::paint")) {
      painter->drawText(busIoNameRect(shape->boundingRect(), name, isPortOrientationUp()),
                        Qt::AlignRight | Qt::AlignVCenter, name);
    }
  }
  GraphicalLogicComponent::paint(painter, option, widget);
}

QRectF GraphicalBusOutput::boundingRect() const
{
  return busIoNamedBounds(getItemShape(), getComponentName(),
                          GraphicalLogicComponent::boundingRect(), isPortOrientationUp());
}

}  // namespace SILICON::ui
