/*
  Copyright (c) 2025. Giulio Cocconi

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

#include "graphicalGates.hpp"

#include <stdexcept>

namespace SILICON::ui {
using namespace SILICON::core;

GraphicalGate::GraphicalGate(const std::shared_ptr<Gate> gate, QGraphicsItem* shape,
                             QGraphicsItem* parent, bool scanShape)
  : GraphicalLogicComponent(gate, shape, parent, scanShape)
{
  isEditable = false;
  updatePortSizes();
}

void GraphicalGate::updatePortSizes()
{
  if (!associatedComponent)
    return;

  const auto count = associatedComponent->inputBuses().size();
  if (count < 1 || count > 2 || associatedComponent->outputBuses().size() != 1)
    throw std::logic_error("GraphicalGate requires one or two inputs and one output");

  if (inputPorts.size() == count) {
    GraphicalLogicComponent::updatePortSizes();
    return;
  }

  const std::vector<PortPair> output{{{}, QPoint(80, 20)}};
  if (count == 1)
    setPorts({{{}, QPoint(-20, 20)}}, output);
  else
    setPorts({{{}, QPoint(-20, 10)}, {{}, QPoint(-20, 30)}}, output);
}

GraphicalNot::GraphicalNot(QGraphicsItem* parent)
  : GraphicalLogicComponent(std::make_shared<NotGate>(nullptr, nullptr),
                            new ThemedSvgItem(":/gates/NOT_ANSI.svg"), parent)
{
  isEditable = false;

  setPorts({PortPair{{}, QPoint(-20, 20)}}, {PortPair{{}, QPoint(80, 20)}});
}

GraphicalTriBuffer::GraphicalTriBuffer(QGraphicsItem* parent)
  : GraphicalLogicComponent(std::make_shared<TriBuffer>(nullptr, nullptr, nullptr),
                            new ThemedSvgItem(":/gates/TRI_BUF.svg"), parent, true)
{
  isEditable     = false;
  printPortNames = false;
  setPorts({PortPair{{}, QPoint(-20, 20)}, PortPair{{}, QPoint(20, 50)}},
           {PortPair{{}, QPoint(80, 20)}});
}

}  // namespace SILICON::ui
