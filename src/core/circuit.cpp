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

#include "circuit.hpp"

#include <algorithm>
#include <cstdint>
#include <format>
#include <limits>
#include <ranges>
#include <stdexcept>
#include <unordered_set>

#include <core/circuitDocument.hpp>
#include <core/component.hpp>
#include <core/io.hpp>
#include <core/memory.hpp>
#include <core/serialization/component_registry.hpp>
#include <core/subcircuit.hpp>
#include <utils/num_formatting.hpp>

#include <logging/logger.hpp>

#include <boost/dynamic_bitset.hpp>
#include <boost/graph/strong_components.hpp>
#include <boost/graph/topological_sort.hpp>

#include <nlohmann/json.hpp>

namespace SILICON::core {

namespace {

  std::vector<uint64_t> readPortIds(const nlohmann::json& component,
                                    std::string_view      field)
  {
    const auto it = component.find(field);
    if (it == component.end())
      return {};
    if (!it->is_array())
      throw std::runtime_error("Port identities must be an array");
    std::vector<uint64_t> ids;
    for (const auto& value : *it)
      ids.push_back(deserializePortId(value));
    return ids;
  }

  const SILICON::logging::Logger circuitLog("circuit");

  using CircuitVertexSet = boost::dynamic_bitset<>;

  [[nodiscard]] bool markVisited(CircuitVertexSet& visited, const VertexDescriptor vertex)
  {
    const auto index = static_cast<std::size_t>(vertex);
    if (index >= visited.size())
      throw std::logic_error(
          "Circuit vertex index exceeds the reachability set size");
    if (visited.test(index))
      return false;

    visited.set(index);
    return true;
  }

  [[nodiscard]] std::string interfacePortName(const PortRole    role,
                                              const std::size_t index)
  {
    return std::format("{}_{}", role == PortRole::Input ? "input" : "output", index);
  }

  [[nodiscard]] std::vector<CircuitPort> boundaryPorts(const CircuitGraph& graph,
                                                       const PortRole      role)
  {
    std::vector<CircuitPort> ports;
    std::unordered_set<uint64_t> identities;
    for (const auto vertex : boost::make_iterator_range(boost::vertices(graph))) {
      const auto& component = graph[vertex].component;
      if (!component || component->metadata().portRole != role)
        continue;

      const auto& buses =
          role == PortRole::Input ? component->outputBuses() : component->inputBuses();
      const auto boundary = std::dynamic_pointer_cast<BoundaryIoComponent>(component);
      const auto identity = boundary ? boundary->portId() : 0;
      for (const auto& bus : buses) {
        if (identity != 0 && !identities.insert(identity).second)
          throw std::runtime_error(
              std::format("Duplicate boundary port identity: {}", identity));
        ports.push_back(
            {.name = component->getPropertyValue<std::string>("name").value_or(
                 interfacePortName(role, ports.size())),
             .bus            = bus,
             .boundaryVertex = vertex,
             .id             = identity});
      }
    }
    return ports;
  }
}  // namespace

Component_ptr Circuit::getComponentByVertexId(VertexDescriptor vertexId) const
{
  if (vertexId >= boost::num_vertices(graph))
    return nullptr;
  return graph[vertexId].component;
}

// --- Internal Helpers ------------------------------------------------------------------

VertexDescriptor Circuit::getOrAddVertex(const Component_ptr& component)
{
  if (!component)
    return {};

  const Component* key = component.get();

  if (auto it = componentToVertex.find(key); it != componentToVertex.end()) {
    return it->second;
  }

  const VertexDescriptor v = boost::add_vertex(VertexProperty{component}, graph);
  componentToVertex.emplace(key, v);

  return v;
}

void Circuit::rebuildEdges(VertexDescriptor v)
{
  const auto cPtr = graph[v].component;
  if (!cPtr)
    return;

  const auto& outputs = cPtr->outputBuses();

  // 1. subrange allows us to use range-based for loops with Boost.Graph
  for (auto target_v : boost::make_iterator_range(boost::vertices(graph))) {
    if (target_v == v)
      continue;

    const auto neighbor = graph[target_v].component;
    if (!neighbor)
      continue;

    for (const Bus& outBus : outputs) {
      const bool sharesWire =
          std::ranges::any_of(neighbor->inputBuses(), [&](const Bus& inBus) {
            return outBus.sharesWireWith(inBus);
          });

      if (sharesWire) {
        auto out_edges = boost::make_iterator_range(boost::out_edges(v, graph));

        const bool isDuplicate = std::ranges::any_of(out_edges, [&](const auto& edge) {
          return boost::target(edge, graph) == target_v && graph[edge].bus == outBus;
        });

        if (!isDuplicate) {
          boost::add_edge(v, target_v, EdgeProperty{outBus}, graph);
        }
      }
    }
  }
}

std::pair<std::vector<Bus>, std::vector<Bus>> Circuit::getComponentIOs() const
{
  std::vector<Bus> inputs  = {};
  std::vector<Bus> outputs = {};

  for (auto v : boost::make_iterator_range(boost::vertices(graph))) {
    auto cPtr = graph[v].component;
    if (!cPtr)
      continue;

    for (const Bus& bus : cPtr->inputBuses())
      inputs.push_back(bus);

    for (const Bus& bus : cPtr->outputBuses())
      outputs.push_back(bus);
  }

  std::ranges::sort(inputs);
  inputs.erase(std::ranges::unique(inputs).begin(), inputs.end());

  std::ranges::sort(outputs);
  outputs.erase(std::ranges::unique(outputs).begin(), outputs.end());

  return {std::move(inputs), std::move(outputs)};
}

// --- Topology Map ----------------------------------------------------------------------

void Circuit::buildTopologyMap()
{
  wireListeners.clear();

  for (auto v : boost::make_iterator_range(boost::vertices(graph))) {
    const auto comp = graph[v].component;
    if (!comp)
      continue;

    auto valid_wires =
        comp->inputBuses() | std::views::join
        | std::views::filter([](const auto& wire) { return static_cast<bool>(wire); });

    for (const auto& wire : valid_wires) {
      wireListeners[wire->getId()].push_back(comp);
    }
  }
}
std::vector<Component_weakPtr> Circuit::getListenersForWire(uint64_t wireId) const
{
  auto it = wireListeners.find(wireId);

  if (it == wireListeners.end())
    return {};

  std::vector<Component_weakPtr> result;
  result.reserve(it->second.size());

  for (const auto& ptr : it->second) {
    result.push_back(ptr);
  }

  return result;
}

// --- Constructors ----------------------------------------------------------------------

Circuit::Circuit(const Component_set& components, bool explore)
  : Circuit(std::vector<Component_ptr>(components.begin(), components.end()), explore)
{
}

Circuit::Circuit(const std::vector<Component_ptr>& components, bool explore)
{
  if (!explore) {
    for (const auto& c : components)
      getOrAddVertex(c);

    for (auto v : boost::make_iterator_range(boost::vertices(graph)))
      rebuildEdges(v);
  }

  else {
    for (const auto& c : components)
      addComponent(c);
  }

  buildTopologyMap();
}

Circuit::Circuit(const Component_ptr& component, const bool explore)
{
  if (!explore) {
    getOrAddVertex(component);
  } else {
    addComponent(component);
  }

  buildTopologyMap();
}

// --- Public methods --------------------------------------------------------------------

void Circuit::addComponentRecursive(const Component_ptr&           component,
                                    std::vector<VertexDescriptor>& newlyAdded)
{
  // Already present or null = early return
  if (!component.get() || componentToVertex.contains(component.get()))
    return;

  const VertexDescriptor v = getOrAddVertex(component);
  newlyAdded.push_back(v);

  // Recursively explore neighbors through shared buses
  for (const Bus& bus : component->allBuses())
    for (const auto& c : getComponentsForBus(bus))
      addComponentRecursive(c, newlyAdded);
}

void Circuit::addComponent(const Component_ptr& component)
{
  std::vector<VertexDescriptor> newlyAdded;
  addComponentRecursive(component, newlyAdded);

  // Rebuild edges for every vertex (including newly added ones).
  // This is safe because addComponent guards against re-entry via the map check.
  for (VertexDescriptor v : newlyAdded)
    rebuildEdges(v);

  buildTopologyMap();
}

void Circuit::removeComponent(const Component_ptr& component)
{
  if (!component)
    return;

  auto it = componentToVertex.find(component.get());
  if (it == componentToVertex.end())
    return;

  VertexDescriptor v = it->second;

  boost::clear_vertex(v, graph);
  boost::remove_vertex(v, graph);

  componentToVertex.clear();

  for (auto vd : boost::make_iterator_range(vertices(graph))) {
    componentToVertex[graph[vd].component.get()] = vd;
  }

  buildTopologyMap();
}

std::optional<VertexDescriptor> Circuit::getVertexId(const Component* component) const
{
  if (!component)
    return std::nullopt;

  if (auto it = componentToVertex.find(component); it != componentToVertex.end())
    return it->second;

  return std::nullopt;
}

std::vector<Bus> Circuit::getInputs() const
{
  auto ports = getInputPorts();
  return ports | std::views::transform(&CircuitPort::bus)
         | std::ranges::to<std::vector>();
}

std::vector<CircuitPort> Circuit::getInputPorts() const
{
  return interfacePorts(PortRole::Input);
}

std::vector<CircuitPort> Circuit::interfacePorts(const PortRole role) const
{
  auto ports = boundaryPorts(graph, role);
  if (!ports.empty())
    return ports;

  auto [inputBuses, outputBuses] = getComponentIOs();

  std::ranges::sort(inputBuses);
  std::ranges::sort(outputBuses);

  std::vector<Bus> result;

  if (role == PortRole::Input)
    std::ranges::set_difference(inputBuses, outputBuses, std::back_inserter(result));
  else
    std::ranges::set_difference(outputBuses, inputBuses, std::back_inserter(result));

  std::vector<CircuitPort> fallback;
  fallback.reserve(result.size());
  for (std::size_t index = 0; index < result.size(); ++index)
    fallback.push_back({.name = interfacePortName(role, index), .bus = result[index]});
  return fallback;
}

std::vector<Bus> Circuit::getOutputs() const
{
  auto ports = getOutputPorts();
  return ports | std::views::transform(&CircuitPort::bus)
         | std::ranges::to<std::vector>();
}

std::vector<CircuitPort> Circuit::getOutputPorts() const
{
  return interfacePorts(PortRole::Output);
}

Component_set Circuit::getComponentsForBus(Bus b) const
{
  Component_set connectedComponents;

  // Gather components that are listening to these wires
  for (const auto& wire : b) {
    if (!wire)
      continue;

    for (const auto& weakComp : getListenersForWire(wire->getId())) {
      if (auto comp = weakComp.lock()) {
        connectedComponents.insert(comp);
      }
    }
  }

  // Gather components that output to these wires
  for (auto v : boost::make_iterator_range(boost::vertices(graph))) {
    const auto cPtr = graph[v].component;
    if (!cPtr)
      continue;

    const bool matches = std::ranges::any_of(
        cPtr->outputBuses(), [&](const Bus& outBus) { return b.sharesWireWith(outBus); });

    if (matches) {
      connectedComponents.insert(cPtr);  // Re-use cPtr, no double lookup!
    }
  }

  return connectedComponents;
}

std::vector<CircuitConnection> Circuit::getConnections() const
{
  std::vector<CircuitConnection> connections;
  connections.reserve(boost::num_edges(graph));

  for (const auto edge : boost::make_iterator_range(boost::edges(graph))) {
    const auto sourceVertex    = boost::source(edge, graph);
    const auto targetVertex    = boost::target(edge, graph);
    const auto sourceComponent = graph[sourceVertex].component;
    const auto targetComponent = graph[targetVertex].component;
    if (!sourceComponent || !targetComponent)
      continue;

    const Bus&  bus     = graph[edge].bus;
    const auto& outputs = sourceComponent->outputBuses();
    for (std::size_t sourceBusIndex = 0; sourceBusIndex < outputs.size();
         ++sourceBusIndex) {
      if (outputs[sourceBusIndex] != bus)
        continue;

      const auto& inputs = targetComponent->inputBuses();
      for (std::size_t targetBusIndex = 0; targetBusIndex < inputs.size();
           ++targetBusIndex) {
        if (!bus.sharesWireWith(inputs[targetBusIndex]))
          continue;

        connections.push_back(
            CircuitConnection{.source         = sourceComponent,
                              .target         = targetComponent,
                              .sourceBusIndex = static_cast<unsigned int>(sourceBusIndex),
                              .targetBusIndex = static_cast<unsigned int>(targetBusIndex),
                              .bus            = bus});
      }
    }
  }

  return connections;
}

// --- Wire Reactivity & Cone Subgraphs --------------------------------------------------

Circuit Circuit::getBackwardsSubgraph(const Bus& targetOutput) const
{
  Component_set                 coiComponents;
  std::vector<VertexDescriptor> stack;
  CircuitVertexSet              visited(boost::num_vertices(graph));

  auto valid_target_wires = targetOutput | std::views::filter([](const auto& w) {
                              return static_cast<bool>(w);
                            });

  // Find starting vertices
  for (auto v : boost::make_iterator_range(boost::vertices(graph))) {
    const auto cPtr = graph[v].component;
    if (!cPtr)
      continue;

    // Flatten all output buses into a single stream of wires
    auto out_wires = cPtr->outputBuses() | std::views::join;

    // Check if this component drives ANY of our valid target wires
    const bool drivesWire =
        std::ranges::any_of(valid_target_wires, [&](const auto& wire) {
          return std::ranges::contains(out_wires, wire);  // C++23
        });

    if (drivesWire && markVisited(visited, v)) {
      stack.push_back(v);
    }
  }

  // DFS backwards traversal
  while (!stack.empty()) {
    const VertexDescriptor v = stack.back();
    stack.pop_back();

    if (const auto comp = graph[v].component) {
      coiComponents.insert(comp);
    }

    for (auto edge : boost::make_iterator_range(boost::in_edges(v, graph))) {
      VertexDescriptor sourceVertex = boost::source(edge, graph);
      if (markVisited(visited, sourceVertex)) {
        stack.push_back(sourceVertex);
      }
    }
  }

  return Circuit(coiComponents, false);
}

Circuit Circuit::getForwardSubgraph(const Bus& sourceInput) const
{
  Component_set                 focComponents;
  std::vector<VertexDescriptor> stack;
  CircuitVertexSet              visited(boost::num_vertices(graph));

  auto valid_source_wires = sourceInput | std::views::filter([](const auto& w) {
                              return static_cast<bool>(w);
                            });

  for (const auto& wire : valid_source_wires) {
    for (const auto& weakComp : getListenersForWire(wire->getId())) {
      if (auto cPtr = weakComp.lock()) {
        auto it = componentToVertex.find(cPtr.get());

        if (it != componentToVertex.end() && markVisited(visited, it->second)) {
          stack.push_back(it->second);
        }
      }
    }
  }

  while (!stack.empty()) {
    const VertexDescriptor v = stack.back();
    stack.pop_back();

    if (const auto comp = graph[v].component) {
      focComponents.insert(comp);
    }

    for (auto edge : boost::make_iterator_range(boost::out_edges(v, graph))) {
      VertexDescriptor targetVertex = boost::target(edge, graph);
      if (markVisited(visited, targetVertex)) {
        stack.push_back(targetVertex);
      }
    }
  }

  return Circuit(focComponents, false);
}

// --- Execution Blocks -----------------------------------------------------------------

std::vector<Circuit::SimulationBlock> Circuit::splitCyclic() const
{
  circuitLog.debug("Splitting the circuit in cyclic and acyclic blocks...");
  const auto n = boost::num_vertices(graph);

  // Early exit: Avoids allocating maps and vectors if there's nothing to process.
  if (n == 0)
    return {};

  // --- STEP 1: Identify Strongly Connected Components (SCCs) --------------------------
  // An SCC is a subgraph where every vertex can reach every other vertex. An SCC of size
  // > 1 represents a feedback loop (cycle). BGL guarantees topological order.

  std::vector<int> componentMap(n);
  const auto       vertexIndexMap = boost::get(boost::vertex_index, graph);

  const int numSccs = boost::strong_components(
      graph, boost::make_iterator_property_map(componentMap.begin(), vertexIndexMap));

  // --- STEP 2: Group vertices by their SCC ID ------------------------------------------
  std::vector<std::vector<VertexDescriptor>> sccVertices(numSccs);
  auto [v_begin, v_end] = boost::vertices(graph);

  for (const auto v : std::ranges::subrange(v_begin, v_end)) {
    const auto scc_id = componentMap[boost::get(vertexIndexMap, v)];
    sccVertices[scc_id].push_back(v);
  }

  // This vector acts as an accumulator for adjacent acyclic (DAG) components.
  // We want to combine adjacent DAG segments into a single SimulationBlock to minimize
  // execution overhead.

  std::vector<SimulationBlock>   blocks;
  std::vector<Component_weakPtr> currentDagComps;

  // Helper: finalize and store the accumulated DAG
  auto flushDag = [&]() {
    if (!currentDagComps.empty()) {
      Component_set comps(currentDagComps.begin(), currentDagComps.end());
      auto          execOrder = std::move(currentDagComps);
      blocks.emplace_back(false, Circuit(comps, false), std::move(execOrder));
    }
  };

  // --- STEP 3: Topologically traverse and build SimulationBlocks -----------------------
  // We iterate backwards (numSccs - 1 down to 0) because BGL's component IDs represent a
  // reversed topological sort. High IDs are "upstream" dependencies.

  for (int i = numSccs - 1; i >= 0; --i) {
    const auto& verts    = sccVertices[i];
    bool        isCyclic = verts.size() > 1;

    if (verts.size() == 1) {
      auto [e_begin, e_end] = boost::out_edges(verts.front(), graph);
      isCyclic =
          std::ranges::any_of(std::ranges::subrange(e_begin, e_end), [&](const auto& e) {
            return boost::target(e, graph) == verts.front();
          });
    }

    auto validComps =
        verts | std::views::transform([this](auto v) { return graph[v].component; })
        | std::views::filter([](const auto& comp) { return comp != nullptr; });

    if (isCyclic) {
      // A cycle interrupts standard execution flow. We must flush any pending
      // DAG components so they execute *before* this cycle block.

      flushDag();
      auto cyclicComps = validComps | std::ranges::to<Component_set>();

      if (!cyclicComps.empty()) {
        blocks.emplace_back(true, Circuit(cyclicComps, false),
                            std::vector<Component_weakPtr>{});
      }
    } else {
      for (const auto& comp : validComps)
        currentDagComps.push_back(comp);
    }
  }

  // Finalize the final DAG tail (that's present if the circuit ends with a DAG block)
  flushDag();
  circuitLog.debug(std::format("Found {} blocks!", blocks.size()));
  return blocks;
}

std::vector<VertexDescriptor> Circuit::topologicalOrder() const
{
  std::vector<VertexDescriptor> order;
  order.reserve(boost::num_vertices(graph));

  circuitLog.debug("Topologically sorting the circuit...");
  boost::topological_sort(graph, std::back_inserter(order));

  // Boost's topological_sort produces reverse order, so we need to reverse it.
  std::ranges::reverse(order);

  return order;
}

Circuit::LevelMap Circuit::getLevelMap() const
{
  LevelMap levelMap;

  // Because vertex descriptors are integers 0 to N-1, a flat vector is the fastest way to
  // cache levels.
  std::vector<unsigned int> vertexLevels(boost::num_vertices(graph), 0);

  for (const VertexDescriptor v : topologicalOrder()) {
    unsigned int maxLevel = 0;

    // 1. Calculate the level based on predecessors
    for (const auto& edge : boost::make_iterator_range(boost::in_edges(v, graph))) {
      const VertexDescriptor pred = boost::source(edge, graph);

      // the topological sort guarantees that the pred level has already been processed
      const auto predLevel = vertexLevels[pred];
      maxLevel             = std::max(maxLevel, predLevel + 1);
    }

    // Cache this vertex's level
    vertexLevels[v] = maxLevel;

    // 2. Map the calculated level back to the actual Component
    const Component_weakPtr compWeak = graph[v].component;

    if (compWeak.lock()) {
      levelMap[compWeak] = maxLevel;
    }
  }

  return levelMap;
}

// --- Serialization ---------------------------------------------------------------------

std::string Circuit::serialize() const
{
  nlohmann::ordered_json j = {{"version", SILICON_VERSION},
                              {"components", nlohmann::ordered_json::array()}};

  auto serializeBusList = [](const std::vector<Bus>& buses) -> nlohmann::ordered_json {
    nlohmann::ordered_json busArray = nlohmann::ordered_json::array();
    for (const Bus& bus : buses) {
      nlohmann::ordered_json wireArray = nlohmann::ordered_json::array();
      for (const auto& wire : bus) {
        wireArray.push_back(wire ? nlohmann::ordered_json(wire->getId())
                                 : nlohmann::ordered_json(nullptr));
      }
      busArray.push_back(std::move(wireArray));
    }
    return busArray;
  };

  for (auto [vi, vi_end] = boost::vertices(graph);
       auto v : std::ranges::subrange(vi, vi_end)) {
    if (auto cPtr = graph[v].component) {
      nlohmann::ordered_json propsJson = nlohmann::ordered_json::object();
      for (const auto& [key, val] : cPtr->getProperties()) {
        std::visit(
            [&](const auto& arg) {
              using Value = std::remove_cvref_t<decltype(arg)>;
              if constexpr (std::same_as<Value, BusValue>)
                propsJson[key] = formatValue(arg, BusValueFormat::Raw);
              else
                propsJson[key] = arg;
            },
            val);
      }

      j["components"].push_back(
          nlohmann::ordered_json{{"id", v},
                                 {"type", cPtr->typeName()},
                                 {"properties", propsJson},
                                 {"inputs", serializeBusList(cPtr->getInputs())},
                                 {"outputs", serializeBusList(cPtr->getOutputs())}});
      auto& serialized = j["components"].back();
      if (const auto boundary = std::dynamic_pointer_cast<BoundaryIoComponent>(cPtr))
        serialized["portId"] = boundary->portId();
      if (const auto instance = std::dynamic_pointer_cast<SubcircuitComponent>(cPtr)) {
        if (!instance->inputPortIds().empty())
          serialized["inputPortIds"] = instance->inputPortIds();
        if (!instance->outputPortIds().empty())
          serialized["outputPortIds"] = instance->outputPortIds();
      }
    }
  }

  return j.dump(2);
}

Circuit Circuit::deserialize(const std::string& jsonStr, const ComponentRegistry& reg,
                             const CircuitResolver* resolver)
{
  const auto j = nlohmann::json::parse(jsonStr);

  std::unordered_map<uint64_t, Wire_ptr> wireMap;

  const auto deserializeBusList = [&wireMap](const nlohmann::json& busListJson) {
    std::vector<Bus> buses;
    buses.reserve(busListJson.size());

    for (const auto& busJson : busListJson) {
      std::vector<Wire_ptr> wires;
      wires.reserve(busJson.size());

      for (const auto& wireJson : busJson) {
        if (wireJson.is_null()) {
          wires.push_back(nullptr);
          continue;
        }

        const auto id   = wireJson.get<uint64_t>();
        auto&      wire = wireMap[id];

        if (!wire)
          wire = std::make_shared<Wire>(id, State::UNKNOWN);

        wires.push_back(wire);
      }

      buses.emplace_back(std::move(wires));
    }

    return buses;
  };

  const auto applyProperty = [](const Component_ptr& component, const std::string& key,
                                const nlohmann::json& value, bool busValue) {
    const auto current = component->getProperty(key);
    if (!current || std::holds_alternative<BusValue>(*current) != busValue)
      return;

    if (busValue) {
      if (!value.is_string())
        throw std::runtime_error(
            std::format("BusValue property '{}' must be a string", key));

      component->setProperty(key, busValueFromBits(value.get_ref<const std::string&>()));
      return;
    }

    if (std::dynamic_pointer_cast<Memory>(component)
        && (key == "depthOverride" || key == "dataWidth" || key == "addressWidth"
            || key == "readPorts")
        && (!value.is_number_integer() || value < 0
            || value > std::numeric_limits<int>::max()))
      throw std::invalid_argument(
          "Memory geometry must be a non-negative integer within range");

    if (value.is_string())
      component->setProperty(key, value.get<std::string>());
    else if (value.is_boolean())
      component->setProperty(key, value.get<bool>());
    else if (value.is_number_integer())
      component->setProperty(key, value.get<int>());
  };

  std::vector<std::pair<int, Component_ptr>> parsedComponents;

  if (const auto it = j.find("components"); it != j.end() && it->is_array()) {
    parsedComponents.reserve(it->size());

    // Older clocks had neither names nor boundary identities. Reserve existing
    // values before assigning defaults so loading cannot introduce collisions.
    std::unordered_set<std::string>           usedNames;
    std::unordered_set<uint64_t>              usedPortIds;
    std::unordered_map<std::string, PortRole> portRoles;
    for (const auto& compJson : *it) {
      if (const auto props = compJson.find("properties");
          props != compJson.end() && props->is_object()) {
        if (const auto name = props->find("name");
            name != props->end() && name->is_string())
          usedNames.insert(name->get<std::string>());
      }
      if (const auto type = compJson.find("type"); type != compJson.end()) {
        const auto typeName         = type->get<std::string>();
        const auto [role, inserted] = portRoles.try_emplace(typeName, PortRole::None);
        if (inserted)
          role->second = reg.metadata(typeName).portRole;
        if (role->second != PortRole::None
            && (typeName != ClockComponent::Type || compJson.contains("portId")))
          usedPortIds.insert(deserializeBoundaryPortId(compJson));
      }
    }
    uint64_t    nextClockPortId = 1;
    std::size_t clockNumber     = 0;

    for (const auto& compJson : *it) {
      const auto typeIt = compJson.find("type");
      if (typeIt == compJson.end())
        continue;

      const auto type      = typeIt->get<std::string>();
      auto       component = reg.create(type);

      if (auto subcircuit = std::dynamic_pointer_cast<SubcircuitComponent>(component))
        subcircuit->setCircuitResolver(resolver);

      if (!component) {
        throw std::runtime_error(
            std::format("Failed to create unknown component type: {}", type));
      }

      if (const auto boundary =
              std::dynamic_pointer_cast<BoundaryIoComponent>(component)) {
        // Old documents resolve repeatedly before their first save. Give them a
        // deterministic identity, then persist it independently of vertex renumbering.
        if (type == ClockComponent::Type && !compJson.contains("portId")) {
          while (usedPortIds.contains(nextClockPortId))
            ++nextClockPortId;
          boundary->setPortId(nextClockPortId);
          usedPortIds.insert(nextClockPortId);
        } else {
          boundary->setPortId(deserializeBoundaryPortId(compJson));
        }
      }

      if (type == ClockComponent::Type) {
        ++clockNumber;
        const auto props = compJson.find("properties");
        if (props == compJson.end() || !props->contains("name")) {
          auto name =
              clockNumber == 1 ? std::string("clk") : std::format("clk{}", clockNumber);
          while (usedNames.contains(name))
            name = std::format("clk{}", ++clockNumber);
          component->setProperty("name", name);
          usedNames.insert(std::move(name));
        }
      }

      if (const auto propsIt = compJson.find("properties");
          propsIt != compJson.end() && propsIt->is_object()) {
        const auto memory = std::dynamic_pointer_cast<Memory>(component);
        if (memory) {
          // Select the mode before restoring its initialization policy.
          if (const auto mode = propsIt->find("type"); mode != propsIt->end())
            applyProperty(component, "type", *mode, false);
          const auto integer = [&](const char* key, const int fallback) {
            const auto it = propsIt->find(key);
            if (it == propsIt->end())
              return fallback;
            if (!it->is_number_integer() || *it < 0
                || *it > std::numeric_limits<int>::max())
              throw std::invalid_argument(
                  "Memory geometry must be a non-negative integer within range");
            return it->get<int>();
          };
          memory->setGeometry(integer("dataWidth", 8), integer("addressWidth", 1),
                              integer("depthOverride", 0));
        }
        // Apply dimensions atomically before other properties and bus values.
        for (const auto& [key, value] : propsIt->items())
          if (!(memory
                && (key == "dataWidth" || key == "addressWidth"
                    || key == "depthOverride")))
            applyProperty(component, key, value, false);

        for (const auto& [key, value] : propsIt->items())
          applyProperty(component, key, value, true);
      }

      const auto deserializeInterface = [&](std::string_view        name,
                                            const std::vector<Bus>& current) {
        const auto it = compJson.find(name);
        if (it == compJson.end())
          return current;

        if (std::dynamic_pointer_cast<Memory>(component)) {
          // Validate against configured geometry before allocating saved wires.
          if (!it->is_array() || it->size() != current.size())
            throw std::invalid_argument(
                "Saved memory ports do not match configured geometry");
          for (std::size_t port = 0; port < current.size(); ++port)
            if (!(*it)[port].is_array() || (*it)[port].size() != current[port].size())
              throw std::invalid_argument(
                  "Saved memory buses do not match configured geometry");
        }
        if (!it->is_array())
          return current;
        return deserializeBusList(*it);
      };

      auto savedInputs  = deserializeInterface("inputs", component->getInputs());
      auto savedOutputs = deserializeInterface("outputs", component->getOutputs());
      if (const auto instance =
              std::dynamic_pointer_cast<SubcircuitComponent>(component)) {
        instance->restoreConnections(savedInputs, savedOutputs,
                                     readPortIds(compJson, "inputPortIds"),
                                     readPortIds(compJson, "outputPortIds"));
      } else {
        component->setInputs(savedInputs);
        component->setOutputs(savedOutputs);
      }

      /* --- CRITICAL ORDERING STEP ------------------------------------------------------
       * Boost.Graph (using boost::vecS) assigns VertexDescriptors strictly as sequential
       * integers (0, 1, 2...) based on the order vertices are added.
       * Visual components in the JSON rely on these exact VertexDescriptors ('vertexId')
       * to link back to the correct underlying logic component.
       * We must sort the components by their serialized 'id' before inserting them into
       * the graph so that Boost reassigns them the exact same IDs they had when saved.
       */

      // Extract the serialized ID so we know what VertexDescriptor this component
      // originally had
      const auto id = compJson.at("id").get<int>();
      parsedComponents.emplace_back(id, std::move(component));
    }
  }

  std::ranges::sort(parsedComponents, [](const auto& lhs, const auto& rhs) {
    return lhs.first < rhs.first;
  });

  Circuit result;
  result.ownedComponents.reserve(parsedComponents.size());

  // Insert components in strict serialized order
  for (auto& [id, component] : parsedComponents) {
    result.getOrAddVertex(component);  // Boost assigns ID: 0, then 1, then 2...
    result.ownedComponents.push_back(std::move(component));
  }

  // Rebuild the edges for the correctly-aligned vertices
  for (const auto vertex : boost::make_iterator_range(boost::vertices(result.graph))) {
    result.rebuildEdges(vertex);
  }

  result.ownedWires = wireMap | std::views::values | std::ranges::to<std::vector>();

  result.buildTopologyMap();
  return result;
}

}  // namespace SILICON::core
