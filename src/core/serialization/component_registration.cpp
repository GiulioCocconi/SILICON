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

#include <core/serialization/component_registry.hpp>

#include <core/component.hpp>
#include <core/flipflops.hpp>
#include <core/gates.hpp>
#include <core/io.hpp>
#include <core/memory.hpp>
#include <core/register.hpp>
#include <core/subcircuit.hpp>
#include <extraComponents/arithmetic.hpp>
#include <extraComponents/multiplexer.hpp>
#include <extraComponents/utils.hpp>

namespace SILICON::core {
using namespace SILICON::extra;

template <typename T> inline void registerComponent(ComponentRegistry& registry)
{
  static_assert(HasType<T>,
                "T must have a static constexpr std::string_view Type member");
  registry.registerType(std::string(T::Type), [] { return std::make_shared<T>(); });
}

void registerAllComponents(ComponentRegistry& registry)
{
  registerComponent<AndGate>(registry);
  registerComponent<OrGate>(registry);
  registerComponent<NotGate>(registry);
  registerComponent<TriBuffer>(registry);
  registerComponent<NandGate>(registry);
  registerComponent<NorGate>(registry);
  registerComponent<XorGate>(registry);

  registerComponent<ConstantComponent>(registry);
  registerComponent<Clock>(registry);
  registerComponent<DummyInputComponent>(registry);
  registerComponent<DummyBusInputComponent>(registry);
  registerComponent<DummyOutputComponent>(registry);
  registerComponent<DummyBusOutputComponent>(registry);

  registerComponent<DFlipFlop>(registry);
  registerComponent<EFlipFlop>(registry);
  registerComponent<DLatch>(registry);
  registerComponent<JKFlipFlop>(registry);
  registerComponent<Register>(registry);
  registerComponent<Memory>(registry);
  registerComponent<SubcircuitComponent>(registry);

  registerComponent<Extender>(registry);
  registerComponent<Complementer>(registry);
  registerComponent<HalfAdder>(registry);
  registerComponent<FullAdder>(registry);
  registerComponent<AdderNBits>(registry);
  registerComponent<Shifter>(registry);
  registerComponent<Multiplier>(registry);
  registerComponent<Divider>(registry);
  registerComponent<Comparator>(registry);
  registerComponent<Multiplexer>(registry);
  registerComponent<Demultiplexer>(registry);
  registerComponent<Decoder>(registry);

  registerComponent<WireSplitter>(registry);
  registerComponent<WireMerger>(registry);
}

}  // namespace SILICON::core
