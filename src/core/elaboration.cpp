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

#include "elaboration.hpp"

#include <format>
#include <stdexcept>
#include <unordered_map>
#include <utility>

#include <boost/graph/graph_traits.hpp>

#include <core/activeKeyGuard.hpp>
#include <core/circuitDocument.hpp>
#include <core/io.hpp>
#include <core/memory.hpp>
#include <core/serialization/component_registry.hpp>
#include <core/subcircuit.hpp>

namespace SILICON::simulation {

using namespace SILICON::core;

namespace {

  using WirePtrMap = std::unordered_map<const Wire*, Wire_ptr>;

  /**
   * @brief Shared services, outputs, and recursion state for one elaboration.
   *
   * Every circuit instance appends its primitives to the same runtime topology and
   * identity table. Instance-specific wire mappings and source paths belong to
   * InstanceContext.
   */
  struct ElaborationContext {
    /** @brief Borrowed registry used to construct runtime primitives. */
    const ComponentRegistry& registry;
    /** @brief Optional borrowed resolver used to expand subcircuit definitions. */
    const CircuitResolver* resolver;
    /** @brief Runtime primitives accumulated across all expanded instances. */
    Component_set components;
    /** @brief Runtime primitives indexed by their hierarchical source identities. */
    RuntimeComponents runtimeComponents;
    /** @brief Active ancestor slugs, maintained by ActiveKeyGuard for cycle detection. */
    std::vector<std::string> activeSubcircuits = {};
  };

  /**
   * @brief Wire mappings and source correspondence for one circuit instance.
   *
   * Each recursive expansion owns a separate context. Root wire mappings reuse the
   * source wires; child mappings connect boundary wires to the parent instance and
   * lazily clone internal wires. This keeps repeated instances independent.
   */
  struct InstanceContext {
    /** @brief Source wires mapped to runtime wires within this instance. */
    WirePtrMap wireMap;
    /** @brief Enclosing instance path; empty for the root circuit. */
    RuntimeComponentId parentId = {};
    /** @brief Display-name prefix, including its trailing separator; empty at root. */
    std::string parentName = {};
    /**
     * @brief Original document vertices before boundary removal reindexed the graph.
     *
     * Keys borrow components from the circuit being traversed. Components absent
     * from this map use their current graph vertex, including all root components.
     */
    std::unordered_map<const Component*, VertexDescriptor> sourceVertices = {};
  };

  [[nodiscard]] Wire_ptr mappedWire(const Wire_ptr& sourceWire, WirePtrMap& wireMap)
  {
    if (!sourceWire)
      return nullptr;

    if (const auto it = wireMap.find(sourceWire.get()); it != wireMap.end())
      return it->second;

    auto mapped = std::make_shared<Wire>(sourceWire->getCurrentState());
    wireMap.emplace(sourceWire.get(), mapped);
    return mapped;
  }

  [[nodiscard]] Bus remapBus(const Bus& bus, WirePtrMap& wireMap)
  {
    std::vector<Wire_ptr> wires;
    wires.reserve(bus.size());

    for (const auto& wire : bus)
      wires.push_back(mappedWire(wire, wireMap));

    return Bus(std::move(wires));
  }

  [[nodiscard]] std::vector<Bus> remapBuses(const std::vector<Bus>& buses,
                                            WirePtrMap&             wireMap)
  {
    std::vector<Bus> remapped;
    remapped.reserve(buses.size());

    for (const auto& bus : buses)
      remapped.push_back(remapBus(bus, wireMap));

    return remapped;
  }

  void mapInterfaceWires(const std::vector<CircuitPort>& internalPorts,
                         const std::vector<Bus>& externalBuses, WirePtrMap& wireMap)
  {
    for (std::size_t busIndex = 0; busIndex < internalPorts.size(); ++busIndex) {
      const auto& internalBus = internalPorts[busIndex].bus;
      for (std::size_t bit = 0; bit < internalBus.size(); ++bit) {
        const auto index = static_cast<unsigned short>(bit);
        if (internalBus[index] && externalBuses[busIndex][index])
          wireMap[internalBus[index].get()] = externalBuses[busIndex][index];
      }
    }
  }

  void validateInterface(const std::string_view          subcircuitKey,
                         const std::string_view          direction,
                         const std::vector<CircuitPort>& definitionPorts,
                         const std::vector<Bus>&         instanceBuses)
  {
    if (definitionPorts.size() != instanceBuses.size()) {
      throw std::runtime_error(std::format(
          "Module '{}' {} bus count mismatch: definition has {}, instance has {}",
          subcircuitKey, direction, definitionPorts.size(), instanceBuses.size()));
    }

    for (std::size_t busIndex = 0; busIndex < definitionPorts.size(); ++busIndex) {
      if (definitionPorts[busIndex].bus.size() == instanceBuses[busIndex].size())
        continue;

      throw std::runtime_error(std::format(
          "Module '{}' {} bus {} width mismatch: definition has {}, instance has {}",
          subcircuitKey, direction, busIndex, definitionPorts[busIndex].bus.size(),
          instanceBuses[busIndex].size()));
    }
  }

  /**
   * @brief Appends one circuit instance and its expanded descendants to the runtime.
   *
   * Primitives are cloned and registered with identities formed by appending their
   * source vertex to the enclosing instance path. Subcircuit placeholders recurse
   * into resolved definitions with new instance contexts.
   *
   * @param[in] circuit Source circuit whose topology remains unchanged.
   * @param[in,out] context Shared cloning services, runtime outputs, and cycle state.
   * @param[in] instance Instance-local mappings and source path, passed by value so
   * the traversal owns them. Callers move wire and provenance maps into child contexts.
   * @throws std::runtime_error If a component cannot be cloned, a subcircuit cannot
   * be resolved, an interface is incompatible, or a recursive dependency is detected.
   */
  void appendCircuit(const Circuit& circuit, ElaborationContext& context,
                     InstanceContext instance);

  Component_ptr appendClonedComponent(const Component_ptr& component,
                                      ElaborationContext& context, WirePtrMap& wireMap)
  {
    auto cloned = context.registry.create(component->typeName());
    if (!cloned) {
      throw std::runtime_error(std::format("Failed to create unknown component type: {}",
                                           component->typeName()));
    }

    auto properties = component->getProperties();
    std::erase_if(properties,
                  [&](const auto& field) { return !cloned->getProperty(field.first); });
    cloned->setProperties(properties);
    if (const auto boundary = std::dynamic_pointer_cast<BoundaryIoComponent>(component))
      std::dynamic_pointer_cast<BoundaryIoComponent>(cloned)->setPortId(
          boundary->portId());

    if (const auto sourceMemory = std::dynamic_pointer_cast<Memory>(component)) {
      const auto clonedMemory = std::dynamic_pointer_cast<Memory>(cloned);
      clonedMemory->refreshBinaryContents(sourceMemory->binaryContentsSnapshot());
      clonedMemory->validateInitialization();
    }

    auto inputs = remapBuses(component->getInputs(), wireMap);
    cloned->setInputs(inputs);

    auto outputs = remapBuses(component->getOutputs(), wireMap);
    cloned->setOutputs(outputs);

    context.components.insert(cloned);
    return cloned;
  }

  /**
   * @brief Resolves a subcircuit and appends its implementation with mapped boundaries.
   *
   * ActiveKeyGuard tracks the slug for the duration of this expansion and removes
   * it on return or exception, allowing sibling instances of the same definition.
   *
   * @param[in] component Source subcircuit placeholder to expand.
   * @param[in,out] context Shared elaboration services, outputs, and ancestor slugs.
   * @param[in,out] parentWireMap Parent mappings used to resolve the instance buses.
   * @param[in] id Source path of the placeholder, moved into the child context.
   * @param[in] name Child display-name prefix, including its trailing separator.
   */
  void appendSubcircuitInstance(const Component_ptr& component,
                                ElaborationContext& context, WirePtrMap& parentWireMap,
                                RuntimeComponentId id, std::string name)
  {
    const auto slug = component->getPropertyValue<std::string>("slug");
    if (!slug)
      throw std::runtime_error("Subcircuit component is missing a string slug property");

    const auto     key = std::format("subcircuit:{}", *slug);
    ActiveKeyGuard activeSubcircuit(context.activeSubcircuits, *slug,
                                    "Recursive subcircuit dependency detected: ");

    if (!context.resolver)
      throw std::runtime_error("Subcircuit elaboration requires a circuit resolver");
    auto       definition = context.resolver->resolve(*slug);
    const auto instance   = std::dynamic_pointer_cast<SubcircuitComponent>(component);
    const auto inputs     = instance->inputsForPorts(definition.inputs);
    const auto outputs    = instance->outputsForPorts(definition.outputs);
    validateInterface(key, "input", definition.inputs, inputs);
    validateInterface(key, "output", definition.outputs, outputs);

    auto externalInputs  = remapBuses(inputs, parentWireMap);
    auto externalOutputs = remapBuses(outputs, parentWireMap);

    WirePtrMap subcircuitWireMap;
    mapInterfaceWires(definition.inputs, externalInputs, subcircuitWireMap);
    mapInterfaceWires(definition.outputs, externalOutputs, subcircuitWireMap);

    appendCircuit(definition.circuit, context,
                  {.wireMap        = std::move(subcircuitWireMap),
                   .parentId       = std::move(id),
                   .parentName     = std::move(name),
                   .sourceVertices = std::move(definition.sourceVertices)});
  }

  void appendCircuit(const Circuit& circuit, ElaborationContext& context,
                     InstanceContext instance)
  {
    const auto& graph = circuit.getGraph();
    for (const auto vertex : boost::make_iterator_range(boost::vertices(graph))) {
      auto component = graph[vertex].component;
      if (!component)
        continue;

      const auto original = instance.sourceVertices.find(component.get());
      const auto sourceVertex =
          original == instance.sourceVertices.end() ? vertex : original->second;
      auto id = instance.parentId;
      id.path.push_back(sourceVertex);
      const bool subcircuit = component->typeName() == SubcircuitComponent::Type;
      auto       label =
          component->getPropertyValue<std::string>(subcircuit ? "instanceName" : "name")
              .value_or("");
      if (label.empty() && subcircuit)
        label = component->getPropertyValue<std::string>("slug").value_or("");
      if (label.empty())
        label = component->typeName();
      // Vertices disambiguate duplicate labels; paths, rather than labels, are keys.
      const auto name = std::format("{}{}[{}]", instance.parentName, label, sourceVertex);

      if (subcircuit) {
        appendSubcircuitInstance(component, context, instance.wireMap, std::move(id),
                                 name + " / ");
        continue;
      }

      auto cloned = appendClonedComponent(component, context, instance.wireMap);
      context.runtimeComponents.emplace(std::move(id),
                                        RuntimeComponent{name, std::move(cloned)});
    }
  }

  [[nodiscard]] WirePtrMap seedRootWireMap(const Circuit& circuit)
  {
    struct InputDrive {
      Wire_ptr          wire;
      State             state;
      Component_weakPtr source;
    };
    std::vector<InputDrive> externalInputs;
    for (const auto& [_component, vertex] : circuit.getComponentToVertex()) {
      const auto component = circuit.getComponentByVertexId(vertex);
      if (!std::dynamic_pointer_cast<DummyInputComponent>(component)
          && !std::dynamic_pointer_cast<DummyBusInputComponent>(component))
        continue;
      for (const auto& bus : component->outputBuses())
        for (const auto& wire : bus)
          if (wire) {
            if (const auto state = wire->getDriverState(component))
              externalInputs.push_back({wire, *state, component});
          }
    }
    WirePtrMap wireMap;
    for (const auto& [component, _vertex] : circuit.getComponentToVertex()) {
      if (!component)
        continue;

      auto seedBus = [&wireMap, &externalInputs](const Bus& bus) {
        for (const auto& wire : bus) {
          if (!wire || wireMap.contains(wire.get()))
            continue;

          if (const auto state = wire->getDriverState({}))
            externalInputs.push_back({wire, *state, {}});

          // Root wires remain visible to the UI. Retire drives from the previous
          // runtime, retaining explicit initialization seeds until initial evaluation.
          if (wire->hasDrivers())
            wire->clearDrivers();
          wireMap.emplace(wire.get(), wire);
        }
      };

      for (const auto& bus : component->allBuses())
        seedBus(bus);
    }
    for (const auto& drive : externalInputs)
      drive.wire->setCurrentState(drive.state, drive.source);
    return wireMap;
  }

}  // namespace

CircuitElaborator::CircuitElaborator(const ComponentRegistry& registry,
                                     const CircuitResolver*   resolver)
  : registry(registry), resolver(resolver)
{
}

ElaboratedCircuit CircuitElaborator::elaborate(const Circuit& sourceCircuit) const
{
  ElaborationContext context{.registry          = registry,
                             .resolver          = resolver,
                             .components        = {},
                             .runtimeComponents = {}};
  appendCircuit(sourceCircuit, context, {.wireMap = seedRootWireMap(sourceCircuit)});

  return {std::make_shared<Circuit>(context.components, false),
          std::move(context.runtimeComponents)};
}

}  // namespace SILICON::simulation
