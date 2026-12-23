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

#pragma once

#include <compare>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include <core/circuit.hpp>

namespace SILICON::core {
class ComponentRegistry;
}

namespace SILICON::simulation {

using namespace SILICON::core;

namespace core = SILICON::core;

/** Source vertices from the root through each instance to a primitive. Identity is
 * scoped to a fixed source snapshot, independent of pointers and display names. */
struct RuntimeComponentId {
  std::vector<VertexDescriptor> path;
  auto                          operator<=>(const RuntimeComponentId&) const = default;
};

/** Debugger metadata for one elaborated primitive, including nested instances. */
struct RuntimeComponent {
  /** One display label per vertex in the corresponding RuntimeComponentId. */
  std::vector<std::string>         labels;
  std::shared_ptr<const Component> component;
};

using RuntimeComponents = std::map<RuntimeComponentId, RuntimeComponent>;

/** Runtime topology and its source correspondence are produced together. */
struct ElaboratedCircuit {
  std::shared_ptr<Circuit> circuit;
  RuntimeComponents        components;
  /** Root source wires joined by a shared subcircuit boundary. */
  std::unordered_map<const Wire*, Wire_ptr> rootWireAliases;
};

/**
 * @brief Converts source designs into simulator-ready runtime circuits.
 *
 * @details Runtime elaboration is the boundary between editing/serialization and
 * simulation:
 *
 * 1. The source Circuit is left structurally unchanged and may still contain
 *    placeholder components such as SubcircuitComponent.
 * 2. Primitive components are cloned into a new runtime circuit. Root-level wires are
 *    reused where possible. Aliased root wires can be looked up in rootWireAliases.
 * 3. SubcircuitComponent instances are replaced by their project subcircuit's core
 *    Circuit. The subcircuit interface wires are mapped to the parent instance buses,
 *    while internal wires are cloned so repeated instances are independent.
 * 4. Nested subcircuits are elaborated recursively with active-slug cycle detection.
 * 5. The returned circuit is the only circuit that should be passed to Simulator.
 *
 * This keeps saved project JSON and UI-facing component structure unchanged while
 * ensuring simulation runs through one runtime circuit, one event queue, and one clock.
 */
class CircuitElaborator {
public:
  /**
   * @brief Creates an elaborator using the given component registry for cloning and
   * deserialization.
   * @param registry Registry that must outlive this elaborator.
   * @param resolver Optional non-owning resolver that must outlive this elaborator and
   *                 circuits produced through it.
   */
  explicit CircuitElaborator(const core::ComponentRegistry& registry,
                             const core::CircuitResolver*   resolver = nullptr);

  /**
   * @brief Builds a simulator-ready runtime circuit from a source design.
   *
   * @param sourceCircuit Editable/source circuit to elaborate.
   * @return Runtime circuit and identities for all primitive instances. Paths use
   * source vertices, preserving document vertices when boundary I/O is stripped.
   * @throws std::runtime_error if a component type, subcircuit target, or recursive
   * subcircuit dependency cannot be resolved.
   */
  [[nodiscard]] ElaboratedCircuit elaborate(const Circuit& sourceCircuit) const;

private:
  const core::ComponentRegistry& registry;
  const core::CircuitResolver*   resolver;
};

}  // namespace SILICON::simulation
