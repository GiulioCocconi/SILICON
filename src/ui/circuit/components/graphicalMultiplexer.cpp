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

#include "graphicalMultiplexer.hpp"

#include <algorithm>
#include <stdexcept>
#include <variant>

#include <QGraphicsRectItem>
#include <QPainter>

#include <ui/circuit/diagram/sceneFont.hpp>
#include <ui/shell/theme.hpp>
#include <ui/shell/themedSvgItem.hpp>

namespace SILICON::ui {
using namespace SILICON::core;
using namespace SILICON::extra;

namespace {
  std::shared_ptr<Multiplexer> makeMultiplexer()
  {
    return std::make_shared<Multiplexer>(Bus(2), Bus(1), Wire_ptr{});
  }

  std::shared_ptr<Demultiplexer> makeDemultiplexer()
  {
    return std::make_shared<Demultiplexer>(Bus(1), Bus(1), Bus(2));
  }

  std::shared_ptr<Decoder> makeDecoder()
  {
    return std::make_shared<Decoder>(Bus(1), Bus(1), Bus(2));
  }

  int getMuxWidth(const int numberOfInputs)
  {
    return std::max(150, 40 + (numberOfInputs - 1) * 40);
  }

  class LabeledMuxRectItem : public QGraphicsRectItem {
  public:
    explicit LabeledMuxRectItem(const QRectF& rect, QString label)
      : QGraphicsRectItem(rect), label(std::move(label))
    {
    }

    void paint(QPainter* painter, const QStyleOptionGraphicsItem* option,
               QWidget* widget) override
    {
      Q_UNUSED(option);
      Q_UNUSED(widget);

      painter->save();
      painter->setPen(QPen(ThemeEngine::getColor(theme::ColorToken::Ink), 3));
      painter->setBrush(ThemeEngine::getColor(theme::ColorToken::Internal));
      painter->drawRect(rect());

      painter->setPen(QPen(ThemeEngine::getColor(theme::ColorToken::Ink)));
      static const QFont labelFont = sceneFont("NovaMono", 12);
      painter->setFont(labelFont);
      painter->drawText(rect().adjusted(6, 6, -6, -6), label,
                        QTextOption(Qt::AlignCenter));
      painter->restore();
    }

  private:
    QString label;
  };

  QGraphicsItem* busShape(const int busSize, const int selectionSize, const bool demux,
                          const int distinctInputs = 0)
  {
    const int     dataBusCount = distinctInputs > 0 ? distinctInputs : 1 << selectionSize;
    const int     width        = getMuxWidth(dataBusCount);
    constexpr int HEIGHT       = 90;
    QString label = demux ? QString("%1 demux 1 to %2").arg(busSize).arg(dataBusCount)
                          : QString("%1 mux %2 to 1").arg(busSize).arg(dataBusCount);
    if (!demux && dataBusCount != 1 << selectionSize)
      label = QString("%1-bit mux\n%2 choices / %3 selections")
                  .arg(busSize)
                  .arg(dataBusCount)
                  .arg(1 << selectionSize);
    return new LabeledMuxRectItem(QRectF(0, 0, width, HEIGHT), label);
  }

  std::vector<PortPair> northBusPorts(const int count, const QString& prefix,
                                      const int width)
  {
    std::vector<PortPair> ports;
    ports.reserve(static_cast<std::size_t>(count));

    const int startX = (width - (count - 1) * 40) / 2;
    for (int index = 0; index < count; ++index)
      ports.emplace_back(
          PortPair{QString("%1[%2]").arg(prefix).arg(index),
                   DiagramScene::snapToGrid(QPoint(startX + index * 40, -20))});

    return ports;
  }
}  // namespace

// --- Graphical Multiplexer -------------------------------------------------------------

GraphicalMultiplexer::GraphicalMultiplexer(QGraphicsItem* parent)
  : GraphicalLogicComponent(makeMultiplexer(),
                            new ThemedSvgItem(":/other_components/MUX.svg"), parent, true)
{
  printPortNames = true;
  setupCallbacks();
  updateLayout(1, 1);
}

Multiplexer* GraphicalMultiplexer::getComponentAsMultiplexer() const
{
  auto* multiplexer = dynamic_cast<Multiplexer*>(associatedComponent.get());
  if (!multiplexer)
    throw std::logic_error("GraphicalMultiplexer requires a Multiplexer component");
  return multiplexer;
}

void GraphicalMultiplexer::setupCallbacks()
{
  if (!associatedComponent)
    return;

  associatedComponent->setPropertyCallback(
      "selectionSize", [this](const PropertyValue& value) {
        return applySelectionSize(std::get<int>(value));
      });

  associatedComponent->setPropertyCallback("busSize", [this](const PropertyValue& value) {
    return applyBusSize(std::get<int>(value));
  });
  associatedComponent->setPropertyCallback(
      "selectionTable", [this](const PropertyValue& value) {
        const auto result =
            getComponentAsMultiplexer()->setSelectionTable(std::get<std::string>(value));
        updateLayout(
            associatedComponent->getPropertyValue<int>("selectionSize").value_or(1),
            associatedComponent->getPropertyValue<int>("busSize").value_or(1));
        return result;
      });
}

void GraphicalMultiplexer::updateLayout(const int selectionSize, const int busSize)
{
  const int dataBusCount = static_cast<int>(associatedComponent->inputBuses().size()) - 1;

  if (busSize > 1 || selectionSize > 1 || dataBusCount != 1 << selectionSize) {
    setItemShape(busShape(busSize, selectionSize, false, dataBusCount));
    const int width = getMuxWidth(dataBusCount);

    auto inputs = northBusPorts(dataBusCount, "d", width);
    inputs.emplace_back("sel", QPoint(-20, 50));
    setPorts(inputs, {PortPair{"out", DiagramScene::snapToGrid(QPoint(width / 2, 110))}});
    const auto& table = getComponentAsMultiplexer()->selectionTableIndices();
    if (!table.empty()) {
      std::vector<QString> values(static_cast<std::size_t>(dataBusCount));
      for (std::size_t first = 0; first < table.size();) {
        const int   port = table[first];
        std::size_t end  = first + 1;
        while (end < table.size() && table[end] == port)
          ++end;
        if (port >= 0 && port < dataBusCount) {
          auto& text = values[static_cast<std::size_t>(port)];
          if (!text.isEmpty())
            text += ", ";
          text += end == first + 1 ? QString::number(first)
                                   : QString("%1–%2").arg(first).arg(end - 1);
        }
        first = end;
      }
      for (int port = 0; port < dataBusCount; ++port)
        getInputPorts()[port]->setToolTip(
            QString("Selected when sel is %1")
                .arg(values[static_cast<std::size_t>(port)]));
    }
    return;
  }

  setItemShape(new ThemedSvgItem(":/other_components/MUX.svg"));
  if (selectionSize == 1) {
    setPorts({PortPair{"d[0]", QPoint(-20, 30)}, PortPair{"d[1]", QPoint(-20, 70)},
              PortPair{"sel", QPoint(60, -10)}},
             {PortPair{"out", QPoint(120, 50)}});
  }
}

int GraphicalMultiplexer::applySelectionSize(const int selectionSize)
{
  const int appliedSelectionSize =
      getComponentAsMultiplexer()->setSelectionSize(selectionSize);
  const int appliedBusSize =
      associatedComponent->getPropertyValue<int>("busSize").value_or(1);
  updateLayout(appliedSelectionSize, appliedBusSize);
  return appliedSelectionSize;
}

int GraphicalMultiplexer::applyBusSize(const int busSize)
{
  const int appliedBusSize = getComponentAsMultiplexer()->setBusSize(busSize);
  const int appliedSelectionSize =
      associatedComponent->getPropertyValue<int>("selectionSize").value_or(1);
  updateLayout(appliedSelectionSize, appliedBusSize);
  return appliedBusSize;
}

void GraphicalMultiplexer::setComponent(const Component_ptr& component)
{
  GraphicalLogicComponent::setComponent(component);
  if (!component)
    return;

  setupCallbacks();
  const int appliedSelSize = getComponentAsMultiplexer()->setSelectionSize(
      component->getPropertyValue<int>("selectionSize").value_or(1));
  const int appliedBusSize = getComponentAsMultiplexer()->setBusSize(
      component->getPropertyValue<int>("busSize").value_or(1));
  updateLayout(appliedSelSize, appliedBusSize);
}

// --- Graphical Demultiplexer -----------------------------------------------------------

GraphicalDemultiplexer::GraphicalDemultiplexer(QGraphicsItem* parent)
  : GraphicalLogicComponent(makeDemultiplexer(),
                            new ThemedSvgItem(":/other_components/DEMUX.svg"), parent,
                            true)
{
  printPortNames = true;
  setupCallbacks();
  updateLayout(1, 1);
}

Demultiplexer* GraphicalDemultiplexer::getComponentAsDemultiplexer() const
{
  auto* demultiplexer = dynamic_cast<Demultiplexer*>(associatedComponent.get());
  if (!demultiplexer)
    throw std::logic_error("GraphicalDemultiplexer requires a Demultiplexer component");
  return demultiplexer;
}

void GraphicalDemultiplexer::setupCallbacks()
{
  if (!associatedComponent)
    return;

  associatedComponent->setPropertyCallback(
      "selectionSize", [this](const PropertyValue& value) {
        return applySelectionSize(std::get<int>(value));
      });

  associatedComponent->setPropertyCallback("busSize", [this](const PropertyValue& value) {
    return applyBusSize(std::get<int>(value));
  });
}

void GraphicalDemultiplexer::updateLayout(const int selectionSize, const int busSize)
{
  const int outputBusCount = 1 << selectionSize;

  if (busSize > 1) {
    setItemShape(busShape(busSize, selectionSize, true));
    const int width = getMuxWidth(outputBusCount);

    setPorts({PortPair{"data", QPoint(width / 2, 110)}, PortPair{"sel", QPoint(-20, 45)}},
             northBusPorts(outputBusCount, "o", width));
    return;
  }

  setItemShape(new ThemedSvgItem(":/other_components/DEMUX.svg"));
  setPorts({PortPair{"d", QPoint(-20, 50)}, PortPair{"sel", QPoint(60, -10)}},
           {PortPair{"out", QPoint(120, 50)}});
}

int GraphicalDemultiplexer::applySelectionSize(const int selectionSize)
{
  const int appliedSelectionSize =
      getComponentAsDemultiplexer()->setSelectionSize(selectionSize);
  const int appliedBusSize =
      associatedComponent->getPropertyValue<int>("busSize").value_or(1);
  updateLayout(appliedSelectionSize, appliedBusSize);
  return appliedSelectionSize;
}

int GraphicalDemultiplexer::applyBusSize(const int busSize)
{
  const int appliedBusSize = getComponentAsDemultiplexer()->setBusSize(busSize);
  const int appliedSelectionSize =
      associatedComponent->getPropertyValue<int>("selectionSize").value_or(1);
  updateLayout(appliedSelectionSize, appliedBusSize);
  return appliedBusSize;
}

void GraphicalDemultiplexer::setComponent(const Component_ptr& component)
{
  GraphicalLogicComponent::setComponent(component);
  if (!component)
    return;

  setupCallbacks();
  const int appliedSelSize = getComponentAsDemultiplexer()->setSelectionSize(
      component->getPropertyValue<int>("selectionSize").value_or(1));
  const int appliedBusSize = getComponentAsDemultiplexer()->setBusSize(
      component->getPropertyValue<int>("busSize").value_or(1));
  updateLayout(appliedSelSize, appliedBusSize);
}

// --- Graphical Decoder -----------------------------------------------------------------

GraphicalDecoder::GraphicalDecoder(QGraphicsItem* parent)
  : GraphicalLogicComponent(
        makeDecoder(), new ThemedSvgItem(":/other_components/DECODER.svg"), parent, true)
{
  printPortNames = true;
  setupCallbacks();
  applySelectionSize(1);
}

Decoder* GraphicalDecoder::getComponentAsDecoder() const
{
  auto* decoder = dynamic_cast<Decoder*>(associatedComponent.get());
  if (!decoder)
    throw std::logic_error("GraphicalDecoder requires a Decoder component");
  return decoder;
}

void GraphicalDecoder::setupCallbacks()
{
  if (!associatedComponent)
    return;

  associatedComponent->setPropertyCallback(
      "selectionSize", [this](const PropertyValue& value) {
        return applySelectionSize(std::get<int>(value));
      });
}

int GraphicalDecoder::applySelectionSize(const int selectionSize)
{
  const int appliedSelectionSize =
      getComponentAsDecoder()->setSelectionSize(selectionSize);

  setPorts({PortPair{"en", QPoint(40, -10)}, PortPair{"sel", QPoint(60, -10)}},
           {PortPair{"out", QPoint(120, 50)}});

  return appliedSelectionSize;
}

void GraphicalDecoder::setComponent(const Component_ptr& component)
{
  GraphicalLogicComponent::setComponent(component);
  if (!component)
    return;

  setupCallbacks();
  applySelectionSize(component->getPropertyValue<int>("selectionSize").value_or(1));
}

}  // namespace SILICON::ui
