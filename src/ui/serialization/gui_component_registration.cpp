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

#include <ui/serialization/gui_component_registration.hpp>

#include <core/flipflops.hpp>
#include <core/gates.hpp>
#include <core/io.hpp>
#include <core/memory.hpp>
#include <core/register.hpp>
#include <extraComponents/arithmetic.hpp>
#include <extraComponents/multiplexer.hpp>
#include <extraComponents/utils.hpp>
#include <ui/circuit/components/graphicalArithmetic.hpp>
#include <ui/circuit/components/graphicalFlipFlops.hpp>
#include <ui/circuit/components/graphicalGates.hpp>
#include <ui/circuit/components/graphicalIO.hpp>
#include <ui/circuit/components/graphicalLink.hpp>
#include <ui/circuit/components/graphicalMemory.hpp>
#include <ui/circuit/components/graphicalMultiplexer.hpp>
#include <ui/circuit/components/graphicalRegister.hpp>
#include <ui/circuit/components/graphicalText.hpp>
#include <ui/circuit/components/graphicalUtils.hpp>
#include <ui/circuit/components/subcircuit/graphicalSubcircuit.hpp>

#include <utility>

namespace SILICON::ui {
using namespace SILICON::core;

void registerAllGUIComponents(GUIComponentFactory& factory)
{
  auto reg = [&factory](std::string name, auto factoryFunc) {
    factory.registerType(std::move(name), std::move(factoryFunc));
  };
  auto regMapped = [&factory](std::string name, std::string coreType, auto factoryFunc) {
    factory.registerType(std::move(name), std::move(factoryFunc),
                         {.coreType = std::move(coreType)});
  };

  factory.registerType(
      std::string(GraphicalText::COMPONENT_TYPE),
      [](QGraphicsItem* p) { return std::make_unique<GraphicalText>(p); },
      {.coreType          = {},
       .graphicalMetadata = ComponentMetadata{.displayName = "Text",
                                              .description = "Multiline text annotation",
                                              .category    = ComponentCategory::Utils,
                                              .ignoreDocumentation = true}});

  factory.registerType(
      std::string(GraphicalLink::COMPONENT_TYPE),
      [](QGraphicsItem* p) { return std::make_unique<GraphicalLink>(p); },
      {.coreType          = {},
       .graphicalMetadata = ComponentMetadata{
           .displayName         = "Link",
           .description         = "Joins wires with the same name within a circuit.",
           .category            = ComponentCategory::Utils,
           .ignoreDocumentation = true}});

  reg(std::string(AndGate::Type),
      [](QGraphicsItem* p) { return std::make_unique<GraphicalAnd>(p); });
  reg(std::string(OrGate::Type),
      [](QGraphicsItem* p) { return std::make_unique<GraphicalOr>(p); });
  reg(std::string(NotGate::Type),
      [](QGraphicsItem* p) { return std::make_unique<GraphicalNot>(p); });
  reg(std::string(TriBuffer::Type),
      [](QGraphicsItem* p) { return std::make_unique<GraphicalTriBuffer>(p); });
  reg(std::string(NandGate::Type),
      [](QGraphicsItem* p) { return std::make_unique<GraphicalNand>(p); });
  reg(std::string(NorGate::Type),
      [](QGraphicsItem* p) { return std::make_unique<GraphicalNor>(p); });
  reg(std::string(XorGate::Type),
      [](QGraphicsItem* p) { return std::make_unique<GraphicalXor>(p); });
  reg(std::string(DFlipFlop::Type),
      [](QGraphicsItem* p) { return std::make_unique<GraphicalDFlipFlop>(p); });
  reg(std::string(EFlipFlop::Type),
      [](QGraphicsItem* p) { return std::make_unique<GraphicalEFlipFlop>(p); });
  reg(std::string(DLatch::Type),
      [](QGraphicsItem* p) { return std::make_unique<GraphicalDLatch>(p); });
  reg(std::string(JKFlipFlop::Type),
      [](QGraphicsItem* p) { return std::make_unique<GraphicalJKFlipFlop>(p); });

  reg(std::string(ConstantComponent::Type),
      [](QGraphicsItem* p) { return std::make_unique<GraphicalConstant>(p); });

  reg(std::string(Clock::Type),
      [](QGraphicsItem* p) { return std::make_unique<GraphicalClock>(p); });

  regMapped(std::string(GraphicalInput::COMPONENT_TYPE),
            std::string(DummyInputComponent::Type),
            [](QGraphicsItem* p) { return std::make_unique<GraphicalInput>(p); });
  regMapped(std::string(GraphicalOutputSingle::COMPONENT_TYPE),
            std::string(DummyOutputComponent::Type),
            [](QGraphicsItem* p) { return std::make_unique<GraphicalOutputSingle>(p); });
  regMapped(std::string(GraphicalBusInput::COMPONENT_TYPE),
            std::string(DummyBusInputComponent::Type),
            [](QGraphicsItem* p) { return std::make_unique<GraphicalBusInput>(p); });
  regMapped(std::string(GraphicalBusOutput::COMPONENT_TYPE),
            std::string(DummyBusOutputComponent::Type),
            [](QGraphicsItem* p) { return std::make_unique<GraphicalBusOutput>(p); });

  reg(std::string(WireSplitter::Type),
      [](QGraphicsItem* p) { return std::make_unique<GraphicalWireSplitter>(p); });
  reg(std::string(WireMerger::Type),
      [](QGraphicsItem* p) { return std::make_unique<GraphicalWireMerger>(p); });

  reg(std::string(Extender::Type),
      [](QGraphicsItem* p) { return std::make_unique<GraphicalExtender>(p); });
  reg(std::string(Complementer::Type),
      [](QGraphicsItem* p) { return std::make_unique<GraphicalComplementer>(p); });
  reg(std::string(HalfAdder::Type),
      [](QGraphicsItem* p) { return std::make_unique<GraphicalHalfAdder>(p); });
  reg(std::string(FullAdder::Type),
      [](QGraphicsItem* p) { return std::make_unique<GraphicalFullAdder>(p); });
  reg(std::string(AdderNBits::Type),
      [](QGraphicsItem* p) { return std::make_unique<GraphicalAdderNBits>(p); });
  reg(std::string(Multiplier::Type),
      [](QGraphicsItem* p) { return std::make_unique<GraphicalMultiplier>(p); });
  reg(std::string(Divider::Type),
      [](QGraphicsItem* p) { return std::make_unique<GraphicalDivider>(p); });
  reg(std::string(Shifter::Type),
      [](QGraphicsItem* p) { return std::make_unique<GraphicalShifter>(p); });
  reg(std::string(Comparator::Type),
      [](QGraphicsItem* p) { return std::make_unique<GraphicalComparator>(p); });
  reg(std::string(Multiplexer::Type),
      [](QGraphicsItem* p) { return std::make_unique<GraphicalMultiplexer>(p); });
  reg(std::string(Demultiplexer::Type),
      [](QGraphicsItem* p) { return std::make_unique<GraphicalDemultiplexer>(p); });
  reg(std::string(Decoder::Type),
      [](QGraphicsItem* p) { return std::make_unique<GraphicalDecoder>(p); });
  reg(std::string(Register::Type),
      [](QGraphicsItem* p) { return std::make_unique<GraphicalRegister>(p); });
  reg(std::string(Memory::Type),
      [](QGraphicsItem* p) { return std::make_unique<GraphicalMemory>(p); });
  reg(std::string(SubcircuitComponent::Type),
      [](QGraphicsItem* p) { return std::make_unique<GraphicalSubcircuitComponent>(p); });
}

}  // namespace SILICON::ui
