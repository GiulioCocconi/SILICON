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

#include "graphicalLink.hpp"

#include <algorithm>
#include <array>
#include <cmath>

#include <QFontMetricsF>
#include <QGraphicsRectItem>
#include <QPainter>
#include <QPainterPath>
#include <QTextOption>

#include <ui/circuit/diagram/grid.hpp>
#include <ui/circuit/diagram/sceneFont.hpp>
#include <ui/shell/theme.hpp>

namespace SILICON::ui {
using namespace SILICON::core;

namespace {

  struct LinkColor {
    theme::ColorToken token;
    const char*       label;
  };

  constexpr std::array linkColors{
      LinkColor{theme::ColorToken::Internal, "DEFAULT"},
      LinkColor{theme::ColorToken::Orange, "ORANGE"},
      LinkColor{theme::ColorToken::Blue, "BLU"},
      LinkColor{theme::ColorToken::Green, "GREEN"},
      LinkColor{theme::ColorToken::Violet, "VIOLET"},
      LinkColor{theme::ColorToken::Grey, "GRAY"},
  };

  class LinkShape : public QGraphicsRectItem {
  public:
    LinkShape(QString name, theme::ColorToken color) : name(std::move(name)), color(color)
    {
      const auto  metrics   = QFontMetricsF(font);
      const auto  textWidth = std::max(metrics.horizontalAdvance(this->name),
                                       metrics.boundingRect(this->name).width());
      const qreal width =
          std::max(60.0, std::ceil((textWidth + 32) / GRID_SIZE) * GRID_SIZE);
      // The tip stays at the item origin when the label changes width.
      setRect(-width, -10, width, 20);
      outline.moveTo(-width + 10, 0);
      outline.lineTo(-width, -10);
      outline.lineTo(-10, -10);
      outline.lineTo(0, 0);
      outline.lineTo(-10, 10);
      outline.lineTo(-width, 10);
      outline.closeSubpath();
    }

    QRectF       boundingRect() const override { return rect(); }
    QPainterPath shape() const override { return outline; }

    void paint(QPainter* painter, const QStyleOptionGraphicsItem*, QWidget*) override
    {
      painter->save();
      painter->setRenderHint(QPainter::Antialiasing);
      const QColor ink = ThemeEngine::getColor(theme::ColorToken::Ink);
      painter->fillPath(outline, ThemeEngine::getColor(color));
      painter->setClipPath(outline, Qt::IntersectClip);
      painter->strokePath(outline,
                          QPen(ink, 6, Qt::SolidLine, Qt::SquareCap, Qt::MiterJoin));
      painter->setPen(ink);
      painter->setFont(font);
      const auto textRect   = rect().adjusted(16, 0, -16, 0);
      const auto horizontal = sceneTransform().m11();
      if (horizontal < 0 && !qFuzzyIsNull(horizontal)) {
        painter->translate(textRect.center());
        painter->rotate(180);
        painter->translate(-textRect.center());
      }
      painter->drawText(textRect, name, QTextOption(Qt::AlignCenter));
      painter->restore();
    }

  private:
    QString           name;
    theme::ColorToken color;
    static inline const QFont font = sceneFont("Quicksand", 11, QFont::Bold);
    QPainterPath      outline;
  };

}  // namespace

GraphicalLink::GraphicalLink(QGraphicsItem* parent) : GraphicalComponent(nullptr, parent)
{
  for (const auto& definition : propertyDefinitions())
    properties.emplace(definition.key, *definition.defaultValue);
  updateShape();
}

const std::string& GraphicalLink::name() const
{
  return std::get<std::string>(properties.at("name"));
}

PropertyDefinitionView GraphicalLink::propertyDefinitions() const
{
  static const std::array definitions = [] {
    std::vector<std::string> colors;
    for (const auto& color : linkColors)
      colors.push_back(theme::tokenName(color.token).toString().toStdString());
    auto name =
        propertyDefinition("name", std::string("Link"), "Shared connection name.");
    auto color  = stringPropertyDefinition("color", "SILICON_INTERNAL", std::move(colors),
                                           "Fill color for matching Links.");
    name.label  = "Name";
    color.label = "Color";
    return std::array{std::move(name), std::move(color)};
  }();
  static const std::vector<const PropertyDefinition*> references{&definitions[0],
                                                                 &definitions[1]};
  return propertyDefinitionView(references);
}

PropertyPresentation GraphicalLink::propertyPresentation(std::string_view key) const
{
  if (key == "color")
    return {.formatValue = [](const PropertyValue& value) {
      const auto token =
          theme::tokenFromName(QString::fromStdString(std::get<std::string>(value)));
      const auto color = std::ranges::find(
          linkColors, token.value_or(theme::ColorToken::Count), &LinkColor::token);
      return color == linkColors.end() ? QString{} : QString::fromLatin1(color->label);
    }};
  return {};
}

void GraphicalLink::updateShape()
{
  const auto token = theme::tokenFromName(
      QString::fromStdString(std::get<std::string>(properties.at("color"))));
  setItemShape(new LinkShape(QString::fromStdString(name()), *token));
}

QPainterPath GraphicalLink::wireCollisionShape() const
{
  const auto*  body = getItemShape();
  QPainterPath clearance;
  // Allow the stroked wire centerline to touch the chevron tip.
  clearance.addEllipse(QPointF{}, 1, 1);
  return body->mapToParent(body->shape()).subtracted(clearance);
}

void GraphicalLink::applyProperty(std::string_view key, const PropertyValue& value)
{
  for (const auto& definition : propertyDefinitions()) {
    if (definition.key != key)
      continue;
    auto& current = properties.at(definition.key);
    if (current != value) {
      current = definition.normalize(value);
      updateShape();
      emit propertiesChanged();
    }
    return;
  }
  throw std::invalid_argument("Unknown Link property: " + std::string(key));
}

nlohmann::ordered_json GraphicalLink::serialize() const
{
  auto json          = GraphicalComponent::serialize();
  json["properties"] = {{"name", name()},
                        {"color", std::get<std::string>(properties.at("color"))}};
  return json;
}

void GraphicalLink::loadSerializedState(const nlohmann::json& json)
{
  if (!json.contains("properties"))
    return;
  const auto& values = json.at("properties");
  if (!values.is_object())
    throw std::invalid_argument("Link properties must be an object");
  for (const auto& definition : propertyDefinitions()) {
    if (!values.contains(definition.key))
      continue;
    auto value = values.at(definition.key).get<std::string>();
    if (definition.key == "color") {
      const auto token = theme::tokenFromName(QString::fromStdString(value));
      // Older drawings could select any theme color.
      if (token && !std::ranges::contains(linkColors, *token, &LinkColor::token))
        value = std::get<std::string>(*definition.defaultValue);
    }
    applyProperty(definition.key, value);
  }
}

}  // namespace SILICON::ui
