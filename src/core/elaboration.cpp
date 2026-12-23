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

#include <logging/logger.hpp>
#include <utils/ranges_wrapper.hpp>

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
    // A definition can use one wire for several boundary pins.
    std::vector<std::pair<Wire_ptr, Wire_ptr>> boundaryAliases = {};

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
    /** @brief Labels for the enclosing instance path. */
    std::vector<std::string> parentLabels = {};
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
                         const std::vector<Bus>& externalBuses, WirePtrMap& wireMap,
                         ElaborationContext& context)
  {
    for (std::size_t busIndex = 0; busIndex < internalPorts.size(); ++busIndex) {
      const auto& internalBus = internalPorts[busIndex].bus;
      for (std::size_t bit = 0; bit < internalBus.size(); ++bit) {
        const auto index = static_cast<unsigned short>(bit);
        const auto& external = externalBuses[busIndex][index];
        if (!internalBus[index] || !external)
          continue;
        const auto [existing, inserted] =
            wireMap.try_emplace(internalBus[index].get(), external);
        if (!inserted && existing->second != external)
          context.boundaryAliases.emplace_back(existing->second, external);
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
   * @param[in] labels Display labels for the placeholder's source path.
   */
  void appendSubcircuitInstance(const Component_ptr& component,
                                ElaborationContext& context, WirePtrMap& parentWireMap,
                                RuntimeComponentId id, std::vector<std::string> labels)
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
    mapInterfaceWires(definition.inputs, externalInputs, subcircuitWireMap, context);
    mapInterfaceWires(definition.outputs, externalOutputs, subcircuitWireMap, context);

    if (!definition.connectivityWarnings.empty()) {
      const auto path = labels | SILICON::views::join_with(std::string_view(" / "))
                        | std::ranges::to<std::string>();
      for (const auto& warning : definition.connectivityWarnings)
        logging::Logger::warning("simulation", std::format("{}: {}", path, warning));
    }

    appendCircuit(definition.circuit, context,
                  {.wireMap        = std::move(subcircuitWireMap),
                   .parentId       = std::move(id),
                   .parentLabels   = std::move(labels),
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
      auto labels = instance.parentLabels;
      labels.push_back(std::move(label));

      if (subcircuit) {
        appendSubcircuitInstance(component, context, instance.wireMap, std::move(id),
                                 std::move(labels));
        continue;
      }

      auto cloned = appendClonedComponent(component, context, instance.wireMap);
      context.runtimeComponents.emplace(
          std::move(id), RuntimeComponent{std::move(labels), std::move(cloned)});
    }
  }

  [[nodiscard]] WirePtrMap collectRootWires(const Circuit& circuit)
  {
    WirePtrMap wires;
    for (const auto& [component, _vertex] : circuit.getComponentToVertex()) {
      if (!component)
        continue;
      for (const auto& bus : component->allBuses())
        for (const auto& wire : bus)
          if (wire)
            wires.try_emplace(wire.get(), wire);
    }
    return wires;
  }

  [[nodiscard]] WirePtrMap joinBoundaryAliases(ElaborationContext& context,
                                               const WirePtrMap&   rootWires)
  {
    if (context.boundaryAliases.empty())
      return {};

    WirePtrMap parents;
    const auto root = [&](Wire_ptr wire) {
      auto parent = parents.find(wire.get());
      while (parent != parents.end()) {
        auto next = parents.find(parent->second.get());
        if (next != parents.end())
          parent->second = next->second;
        wire   = parent->second;
        parent = parents.find(wire.get());
      }
      return wire;
    };
    for (const auto& [left, right] : context.boundaryAliases) {
      auto first  = root(left);
      auto second = root(right);
      if (first == second)
        continue;
      const bool firstIsRoot  = rootWires.contains(first.get());
      const bool secondIsRoot = rootWires.contains(second.get());
      if ((!firstIsRoot && secondIsRoot)
          || (firstIsRoot == secondIsRoot && first->getId() > second->getId()))
        std::swap(first, second);
      parents.emplace(second.get(), first);
    }

    WirePtrMap resolved;
    for (const auto& [wire, parent] : parents)
      resolved.emplace(wire, root(parent));

    for (const auto& component : context.components) {
      // Only remap joined wires. Ordinary wires already belong to this runtime.
      auto canonicalBuses = [&](std::vector<Bus> buses) {
        for (auto& bus : buses)
          for (auto& wire : bus)
            if (const auto alias = resolved.find(wire.get()); alias != resolved.end())
              wire = alias->second;
        return buses;
      };
      component->setInputs(canonicalBuses(component->getInputs()));
      component->setOutputs(canonicalBuses(component->getOutputs()));
    }
    std::erase_if(resolved,
                  [&](const auto& entry) { return !rootWires.contains(entry.first); });
    return resolved;
  }

  void seedRootWires(const Circuit& circuit, const WirePtrMap& wires,
                     const WirePtrMap& aliases)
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
        for (const auto& wire : bus) {
          if (!wire)
            continue;
          auto state = wire->getDriverState(component);
          if (!state)
            if (const auto alias = aliases.find(wire.get()); alias != aliases.end())
              state = alias->second->getDriverState(component);
          if (state)
            externalInputs.push_back({wire, *state, component});
        }
    }

    for (const auto& [_, wire] : wires) {
      if (const auto state = wire->getDriverState({}))
        externalInputs.push_back({wire, *state, {}});
      // Retire old runtime drives while preserving explicit initialization seeds.
      if (wire->hasDrivers())
        wire->clearDrivers();
    }
    for (const auto& [source, target] : aliases) {
      const auto seed = source->getCurrentState();
      if (seed != State::HIGH_IMPEDANCE) {
        const auto current = target->getCurrentState();
        target->forceSetCurrentState(
            current == State::HIGH_IMPEDANCE || current == seed ? seed : State::UNKNOWN);
      }
    }
    for (const auto& drive : externalInputs) {
      const auto  alias = aliases.find(drive.wire.get());
      const auto& wire  = alias == aliases.end() ? drive.wire : alias->second;
      wire->setCurrentState(drive.state, drive.source);
    }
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
  const auto         rootWires = collectRootWires(sourceCircuit);
  appendCircuit(sourceCircuit, context, {.wireMap = rootWires});
  auto aliases = joinBoundaryAliases(context, rootWires);
  seedRootWires(sourceCircuit, rootWires, aliases);

  return {std::make_shared<Circuit>(context.components, false),
          std::move(context.runtimeComponents), std::move(aliases)};
}

}  // namespace SILICON::simulation
