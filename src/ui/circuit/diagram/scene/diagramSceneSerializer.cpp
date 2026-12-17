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

#include "diagramSceneSerializer.hpp"

#include <algorithm>
#include <boost/range/iterator_range.hpp>
#include <cstdint>
#include <format>
#include <limits>
#include <map>
#include <memory>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <QApplication>
#include <QMessageBox>
#include <QPointer>

#include <logging/logger.hpp>

#include <core/circuit.hpp>
#include <core/io.hpp>
#include <core/serialization/component_registry.hpp>
#include <core/subcircuit.hpp>
#include <ui/circuit/components/graphicalIO.hpp>
#include <ui/circuit/components/graphicalLogicComponent.hpp>
#include <ui/circuit/components/graphicalMemory.hpp>
#include <ui/circuit/components/graphicalUtils.hpp>
#include <ui/circuit/components/subcircuit/graphicalSubcircuit.hpp>
#include <ui/circuit/diagram/circuitAutoplacer.hpp>
#include <ui/circuit/diagram/enums.hpp>
#include <ui/circuit/diagram/graphicalComponent.hpp>
#include <ui/circuit/diagram/graphicalWire.hpp>
#include <ui/circuit/diagram/scene/diagramScene.hpp>
#include <ui/circuit/diagram/wireRouting.hpp>
#include <ui/serialization/gui_component_factory.hpp>

namespace SILICON::ui {
using namespace SILICON::core;

namespace {

  const SILICON::logging::Logger uiLogger("ui scene");

  struct PendingWireSegment {
    uint64_t             wireId;
    uint64_t             uiId;
    std::vector<QPointF> points;
  };

  std::shared_ptr<Circuit>
  deserializeCircuitPayload(const nlohmann::json&    payload,
                            const ComponentRegistry& coreRegistry,
                            const CircuitResolver*   resolver)
  {
    if (!payload.contains("circuit"))
      return nullptr;

    return std::make_shared<Circuit>(
        Circuit::deserialize(payload["circuit"].dump(), coreRegistry, resolver));
  }

  void attachProjectContext(GraphicalComponent* component, DiagramScene& scene)
  {
    if (auto* subcircuit = dynamic_cast<GraphicalSubcircuitComponent*>(component))
      subcircuit->setProjectContext(scene.documentStore(), scene.circuitResolver());
    if (auto* memory = dynamic_cast<GraphicalMemory*>(component))
      memory->setDocumentStore(scene.documentStore());
  }

  void attachCoreComponent(GraphicalComponent* component, const nlohmann::json& compJson,
                           const std::shared_ptr<Circuit>& coreCircuit)
  {
    if (!component || !coreCircuit)
      return;

    auto* logicComp =
        category_cast<GraphicalLogicComponent>(component, ItemCategory::LogicComponent);
    if (!logicComp || !compJson.contains("vertexId"))
      return;

    const int vertexId = compJson["vertexId"].get<int>();
    auto      coreComp = coreCircuit->getComponentByVertexId(vertexId);
    if (!coreComp)
      return;

    logicComp->setComponent(coreComp);

    auto* io = category_cast<GraphicalIO>(logicComp, ItemCategory::IO);

    // Output backends remain UI-independent; their graphical state is refreshed by the
    // simulation controller on the GUI thread after each worker job.
    if (auto* gIn = dynamic_cast<GraphicalInput*>(io)) {
      QPointer<GraphicalInput> safeGIn(gIn);
      coreComp->setPropertyCallback("name", [safeGIn](const PropertyValue& value) {
        if (!safeGIn)
          return value;
        safeGIn->triggerGeometryChange();
        return value;
      });
    }
  }

  nlohmann::json componentJsonWithOffset(const nlohmann::json& compJson,
                                         const QPointF&        offset)
  {
    auto result = compJson;
    if (result.contains("position")) {
      result["position"]["x"] = result["position"].value("x", 0.0) + offset.x();
      result["position"]["y"] = result["position"].value("y", 0.0) + offset.y();
    }
    return result;
  }

  QPointF payloadOrigin(const nlohmann::json& payload)
  {
    if (!payload.contains("origin") || !payload["origin"].is_object())
      return {};

    return {payload["origin"].value("x", 0.0), payload["origin"].value("y", 0.0)};
  }

  uint64_t requiredUiId(const nlohmann::json& itemJson)
  {
    if (!itemJson.contains("uiId"))
      throw std::runtime_error("Selection payload item missing uiId");

    return itemJson["uiId"].get<uint64_t>();
  }

  void remapPayloadUiIds(nlohmann::json& payload)
  {
    if (!payload.contains("visual") || !payload["visual"].is_object())
      return;

    std::unordered_map<uint64_t, uint64_t> uiIdRemap;
    std::unordered_map<uint64_t, uint64_t> wireIdRemap;

    // Clipboard paste must get fresh runtime IDs while preserving references shared by
    // multiple serialized items within the same payload.
    auto remapItemIds = [&uiIdRemap](nlohmann::json& itemsJson) {
      if (!itemsJson.is_array())
        return;

      for (auto& itemJson : itemsJson) {
        if (!itemJson.contains("uiId"))
          continue;

        const auto oldUiId = itemJson["uiId"].get<uint64_t>();
        auto&      newUiId = uiIdRemap[oldUiId];

        if (newUiId == 0)
          newUiId = GraphicalItem::generateUiId();

        itemJson["uiId"] = newUiId;
      }
    };

    remapItemIds(payload["visual"]["components"]);
    remapItemIds(payload["visual"]["wires"]);

    auto& wiresJson = payload["visual"]["wires"];
    if (!wiresJson.is_array())
      return;
    for (auto& wireJson : wiresJson) {
      if (!wireJson.contains("wireId"))
        continue;
      const auto oldId = wireJson["wireId"].get<uint64_t>();
      auto&      newId = wireIdRemap[oldId];
      if (!newId)
        newId = GraphicalItem::generateUiId();
      wireJson["wireId"] = newId;
    }
  }

  std::vector<std::unique_ptr<GraphicalComponent>>
  deserializeVisualComponents(const nlohmann::json&           visual,
                              GUIComponentFactory&            guiFactory,
                              const std::shared_ptr<Circuit>& coreCircuit,
                              const QPointF& offset, DiagramScene& scene)
  {
    // Builds graphical components without adding them to the scene, so callers can
    // decide whether insertion should select the new items.
    std::vector<std::unique_ptr<GraphicalComponent>> components;

    const auto visualComponents = visual.find("components");
    if (visualComponents == visual.end() || !visualComponents->is_array())
      return components;

    components.reserve(visualComponents->size());
    for (const auto& sourceCompJson : *visualComponents) {
      auto compJson  = componentJsonWithOffset(sourceCompJson, offset);
      auto component = GraphicalComponent::deserialize(compJson, guiFactory);
      if (!component)
        continue;

      attachCoreComponent(component.get(), compJson, coreCircuit);
      attachProjectContext(component.get(), scene);
      components.push_back(std::move(component));
    }

    return components;
  }

  std::vector<PendingWireSegment> deserializeVisualWires(const nlohmann::json& visual,
                                                         const QPointF&        offset,
                                                         const bool requireWireId)
  {
    // Saved wire groups are read for compatibility; geometry determines connectivity.
    std::vector<PendingWireSegment> wires;

    const auto visualWires = visual.find("wires");
    if (visualWires == visual.end() || !visualWires->is_array())
      return wires;

    wires.reserve(visualWires->size());
    uint64_t fallbackWireId = 1;
    for (const auto& wireJson : *visualWires) {
      if (!wireJson.contains("wireId") && requireWireId)
        throw std::runtime_error("Wire segment missing wireId");
      if (!wireJson.contains("points") || !wireJson["points"].is_array())
        continue;

      std::vector<QPointF> segmentPoints;
      segmentPoints.reserve(wireJson["points"].size());

      for (const auto& pointJson : wireJson["points"]) {
        segmentPoints.emplace_back(pointJson.value("x", 0.0) + offset.x(),
                                   pointJson.value("y", 0.0) + offset.y());
      }

      if (segmentPoints.size() < 2)
        continue;
      if (!isOrthogonalRoute(segmentPoints)
          || orthogonalRouteSelfIntersects(segmentPoints))
        throw std::invalid_argument(
            "A committed wire route must be orthogonal and simple");

      const uint64_t wireId = wireJson.contains("wireId")
                                  ? wireJson["wireId"].get<uint64_t>()
                                  : fallbackWireId++;
      wires.push_back({wireId, wireJson.value("uiId", GraphicalItem::generateUiId()),
                       std::move(segmentPoints)});
    }

    return wires;
  }

  void addVisualComponents(QGraphicsScene&                                  scene,
                           std::vector<std::unique_ptr<GraphicalComponent>> components,
                           const bool selectInserted)
  {
    // Transfers ownership of graphical components to the target scene.
    for (auto& component : components) {
      auto* item = component.release();
      scene.addItem(item);
      item->setSelected(selectInserted);
    }
  }

  void addVisualWires(QGraphicsScene& scene, WireManager& wireManager,
                      std::vector<PendingWireSegment> wires, const bool selectInserted)
  {
    std::map<uint64_t, std::shared_ptr<GraphicalWire>> wireIdToWire;
    for (auto& pending : wires) {
      auto* segment = new GraphicalWireSegment(pending.points.front());
      segment->setUiId(pending.uiId);
      segment->setPoints(std::move(pending.points));

      auto& wire = wireIdToWire[pending.wireId];
      if (!wire)
        wire = wireManager.createWire(1);

      scene.addItem(segment);
      segment->setGraphicalWire(wire.get());
      wireManager.addSegment(segment, false);
      segment->setSelected(selectInserted);
    }
    wireManager.rebuildFromGeometry();
  }

  std::vector<std::unique_ptr<GraphicalComponent>>
  createAutoplacedVisualComponents(const std::shared_ptr<Circuit>& coreCircuit,
                                   GUIComponentFactory&            guiFactory)
  {
    std::vector<std::unique_ptr<GraphicalComponent>> components;
    if (!coreCircuit)
      return components;

    const auto& graph = coreCircuit->getGraph();
    components.reserve(boost::num_vertices(graph));

    for (const auto vertex : boost::make_iterator_range(boost::vertices(graph))) {
      const auto& coreComponent = graph[vertex].component;
      if (!coreComponent)
        continue;

      auto  component      = guiFactory.createForCoreType(coreComponent->typeName());
      auto* logicComponent = category_cast<GraphicalLogicComponent>(
          component.get(), ItemCategory::LogicComponent);
      if (!logicComponent) {
        throw std::runtime_error(
            std::format("Autoplacement visual creation: '{}' is not a logic component",
                        component->getTypeName()));
      }

      nlohmann::json componentJson;
      componentJson["vertexId"] = static_cast<int>(vertex);
      attachCoreComponent(component.get(), componentJson, coreCircuit);
      components.push_back(std::move(component));
    }

    return components;
  }

}  // namespace

/**
 * @brief Scene payload deserialized ahead of time, detached from the host scene.
 *
 * Built by DiagramSceneSerializer::prepareDeserialize() and consumed by
 * applyDeserialize(), so an invalid payload never reaches the live drawing.
 */
class SceneLoadPlan {
public:
  const SILICON::project::DocumentStore* documents = nullptr;
  const CircuitResolver*                 resolver  = nullptr;
  /** @brief True when the payload carries logical simulation properties. */
  bool hasCircuitPart = false;
  /** @brief True when the payload carries a stored drawing. */
  bool hasVisualPart = false;
  /** @brief Authoritative circuit the drawing was deserialized against. */
  std::shared_ptr<Circuit> circuit;
  /** @brief Detached graphical components, not yet owned by any scene. */
  std::vector<std::unique_ptr<GraphicalComponent>> components;
  /** @brief Parsed wire geometry, grouped by their serialized wire identity. */
  std::vector<PendingWireSegment> wires;
};

DiagramSceneSerializer::DiagramSceneSerializer(DiagramScene& scene) : scene(scene) {}

std::string DiagramSceneSerializer::serialize() const
{
  uiLogger.info("Serializing the scene...");
  nlohmann::ordered_json   j;
  std::shared_ptr<Circuit> activeCircuit;
  // The visual drawing and current component properties are the source of truth.
  // refreshConnections leaves invalid nets disconnected, so saving remains safe.
  static_cast<void>(scene.currentConnectionReport());
  {
    Component_set coreComps;
    for (auto* item : scene.items()) {
      auto* comp =
          category_cast<GraphicalLogicComponent>(item, ItemCategory::LogicComponent);
      if (comp && comp->getComponent())
        coreComps.insert(comp->getComponent());
    }
    activeCircuit = std::make_shared<Circuit>(coreComps, false);
  }

  j["circuit"] = nlohmann::json::parse(activeCircuit->serialize());

  nlohmann::ordered_json visualComponents = nlohmann::ordered_json::array();
  const auto&            compToVertexMap  = activeCircuit->getComponentToVertex();

  for (auto* item : scene.items()) {
    if (auto* comp = category_cast<GraphicalComponent>(item, ItemCategory::Component)) {
      auto compJson = comp->serialize();
      compJson.erase("uiId");
      compJson["type"] = comp->getTypeName();

      if (auto* logicComp = category_cast<GraphicalLogicComponent>(
              comp, ItemCategory::LogicComponent)) {
        if (auto component = logicComp->getComponent()) {
          if (auto it = compToVertexMap.find(component.get());
              it != compToVertexMap.end()) {
            compJson["vertexId"] = static_cast<int>(it->second);
          }
        }
      }
      visualComponents.push_back(std::move(compJson));
    }
  }
  j["visual"]["components"] = std::move(visualComponents);

  auto wiresJson = scene.getWireManager().getSegments()
                   | std::views::transform([](const auto& seg) {
                       auto wireJson = seg->serialize();
                       wireJson.erase("uiId");
                       return wireJson;
                     })
                   | std::ranges::to<std::vector>();

  j["visual"]["wires"] = wiresJson;
  return j.dump(2);
}

nlohmann::ordered_json DiagramSceneSerializer::serializeSelection() const
{
  return serializeItems(scene.selectedItems() | std::ranges::to<std::vector>());
}

nlohmann::ordered_json DiagramSceneSerializer::serializeItems(
    const std::vector<QGraphicsItem*>& sceneItems) const
{
  nlohmann::ordered_json payload;
  payload["format"]  = "silicon.circuit.selection";
  payload["version"] = 1;

  nlohmann::ordered_json visualComponents = nlohmann::ordered_json::array();
  nlohmann::ordered_json visualWires      = nlohmann::ordered_json::array();

  Component_set selectedCoreComponents;
  for (auto* item : sceneItems) {
    if (const auto* comp =
            category_cast<GraphicalLogicComponent>(item, ItemCategory::LogicComponent)) {
      if (comp->getComponent())
        selectedCoreComponents.insert(comp->getComponent());
    }
  }

  std::shared_ptr<Circuit> selectedCircuit;
  if (!selectedCoreComponents.empty()) {
    selectedCircuit    = std::make_shared<Circuit>(selectedCoreComponents, false);
    payload["circuit"] = nlohmann::json::parse(selectedCircuit->serialize());
  }

  bool  hasOrigin = false;
  qreal minX      = std::numeric_limits<qreal>::max();
  qreal minY      = std::numeric_limits<qreal>::max();

  auto includePoint = [&](const QPointF& point) {
    hasOrigin = true;
    minX      = std::min(minX, point.x());
    minY      = std::min(minY, point.y());
  };

  for (auto* item : sceneItems) {
    auto* comp = category_cast<GraphicalComponent>(item, ItemCategory::Component);
    if (!comp)
      continue;

    auto compJson    = comp->serialize();
    compJson["type"] = comp->getTypeName();

    if (auto* logicComp =
            category_cast<GraphicalLogicComponent>(comp, ItemCategory::LogicComponent)) {
      if (selectedCircuit && logicComp->getComponent()) {
        const auto& compToVertexMap = selectedCircuit->getComponentToVertex();
        if (auto it = compToVertexMap.find(logicComp->getComponent().get());
            it != compToVertexMap.end()) {
          compJson["vertexId"] = static_cast<int>(it->second);
        }
      }
    }

    if (compJson.contains("position")) {
      includePoint(QPointF(compJson["position"].value("x", comp->pos().x()),
                           compJson["position"].value("y", comp->pos().y())));
    }
    visualComponents.push_back(std::move(compJson));
  }

  for (auto* item : sceneItems) {
    const auto* segment =
        category_cast<GraphicalWireSegment>(item, ItemCategory::WireSegment);
    if (!segment)
      continue;

    auto wireJson = segment->serialize();
    if (wireJson.contains("points") && wireJson["points"].is_array()) {
      for (const auto& pointJson : wireJson["points"]) {
        includePoint(QPointF(pointJson.value("x", 0.0), pointJson.value("y", 0.0)));
      }
    }
    visualWires.push_back(std::move(wireJson));
  }

  payload["origin"] = hasOrigin ? nlohmann::ordered_json{{"x", minX}, {"y", minY}}
                                : nlohmann::ordered_json{{"x", 0.0}, {"y", 0.0}};
  payload["visual"]["components"] = std::move(visualComponents);
  payload["visual"]["wires"]      = std::move(visualWires);

  return payload;
}

void DiagramSceneSerializer::deserialize(const std::string&       jsonStr,
                                         GUIComponentFactory&     guiFactory,
                                         const ComponentRegistry& coreRegistry)
{
  applyDeserialize(prepareDeserialize(jsonStr, guiFactory, coreRegistry));
}

std::shared_ptr<SceneLoadPlan>
DiagramSceneSerializer::prepareDeserialize(const std::string&       jsonStr,
                                           GUIComponentFactory&     guiFactory,
                                           const ComponentRegistry& coreRegistry)
{
  auto j = nlohmann::json::parse(jsonStr);

  auto plan           = std::make_shared<SceneLoadPlan>();
  plan->documents     = scene.documentStore();
  plan->resolver      = scene.circuitResolver();
  plan->hasVisualPart = j.contains("visual");

  if (!j.contains("circuit") && !plan->hasVisualPart)
    throw std::runtime_error("Cannot read the file: it has no circuit or visual data");

  plan->hasCircuitPart = j.contains("circuit");
  if (plan->hasCircuitPart)
    plan->circuit = deserializeCircuitPayload(j, coreRegistry, scene.circuitResolver());

  if (!plan->hasVisualPart) {
    plan->components = createAutoplacedVisualComponents(plan->circuit, guiFactory);
    for (const auto& component : plan->components)
      attachProjectContext(component.get(), scene);
    return plan;
  }

  // Graphical items are built detached from the scene, so an unknown component type or
  // a malformed wire fails here instead of leaving a half-deserialized drawing behind.
  plan->wires      = deserializeVisualWires(j["visual"], QPointF(), true);
  plan->components = deserializeVisualComponents(j["visual"], guiFactory, plan->circuit,
                                                 QPointF(), scene);
  return plan;
}

void DiagramSceneSerializer::applyDeserialize(std::shared_ptr<SceneLoadPlan> plan)
{
  if (!plan)
    throw std::invalid_argument("applyDeserialize requires a prepared scene plan");

  const auto* resolver        = scene.circuitResolver();
  const bool  resolverChanged = plan->resolver != resolver;
  if (resolverChanged || plan->documents != scene.documentStore()) {
    for (const auto& component : plan->components)
      attachProjectContext(component.get(), scene);
  }

  // Subcircuits without graphical items also need the live project's resolver.
  if (resolverChanged && plan->circuit) {
    const auto& graph = plan->circuit->getGraph();
    for (const auto vertex : boost::make_iterator_range(boost::vertices(graph))) {
      if (auto* subcircuit =
              dynamic_cast<SubcircuitComponent*>(graph[vertex].component.get()))
        subcircuit->setCircuitResolver(resolver);
    }
  }

  if (!plan->hasCircuitPart)
    QMessageBox::warning(QApplication::activeWindow(),
                         QObject::tr("Visual circuit warning"),
                         QObject::tr("Simulation properties are not present in the "
                                     "deserialized file; defaults will be used"));
  if (!plan->hasVisualPart)
    scene.clear(false, false);

  scene.setDocumentCircuit(plan->circuit);

  if (!plan->hasVisualPart) {
    const bool hasComponents = !plan->components.empty();
    addVisualComponents(scene, std::move(plan->components), false);
    if (hasComponents)
      scene.autoPlaceCircuit();
    scene.setInteractionMode(InteractionMode::NORMAL_MODE);
    return;
  }

  const bool hasWires = !plan->wires.empty();
  addVisualComponents(scene, std::move(plan->components), false);
  addVisualWires(scene, scene.getWireManager(), std::move(plan->wires), false);

  // Once a visual scene exists, its grouped wires define the editable topology. Rebuild
  // component connections immediately so bus widths and wire identities agree before
  // the first simulation or export.
  scene.getWireManager().calculateJunctions();
  if (!hasWires)
    scene.updateSceneAfterEdit();

  scene.setInteractionMode(InteractionMode::NORMAL_MODE);
}

void DiagramSceneSerializer::loadCircuit(std::shared_ptr<Circuit> circuit,
                                         GUIComponentFactory&     guiFactory,
                                         const bool resolveSubcircuitMetadata)
{
  scene.clear(false, false);
  scene.setDocumentCircuit(std::move(circuit));
  auto components = createAutoplacedVisualComponents(scene.getCircuit(), guiFactory);
  for (auto& component : components)
    attachProjectContext(component.get(), scene);
  if (!resolveSubcircuitMetadata) {
    for (auto& component : components)
      if (auto* subcircuit = dynamic_cast<GraphicalSubcircuitComponent*>(component.get()))
        subcircuit->useAttachedInterfaceMetadata();
  }
  addVisualComponents(scene, std::move(components), false);

  const bool hasLogicComponents = std::ranges::any_of(scene.items(), [](auto* item) {
    return category_cast<GraphicalLogicComponent>(item, ItemCategory::LogicComponent)
           != nullptr;
  });
  if (hasLogicComponents && scene.getCircuit())
    scene.autoPlaceCircuit();
  scene.setInteractionMode(InteractionMode::NORMAL_MODE);
}

bool DiagramSceneSerializer::insertSelection(const nlohmann::json&    payload,
                                             GUIComponentFactory&     guiFactory,
                                             const ComponentRegistry& coreRegistry,
                                             QPointF targetOrigin, const bool isPaste)
{
  if (!payload.is_object() || !payload.contains("visual")
      || !payload["visual"].is_object()) {
    return false;
  }

  auto remappedPayload = payload;
  if (isPaste)
    remapPayloadUiIds(remappedPayload);

  const QPointF pasteOffset =
      DiagramScene::snapToGrid(targetOrigin - payloadOrigin(remappedPayload));
  auto pastedCircuit =
      deserializeCircuitPayload(remappedPayload, coreRegistry, scene.circuitResolver());
  if (isPaste && pastedCircuit) {
    for (const auto& [_component, vertex] : pastedCircuit->getComponentToVertex())
      if (const auto boundary = std::dynamic_pointer_cast<BoundaryIoComponent>(
              pastedCircuit->getComponentByVertexId(vertex)))
        boundary->resetPortId();
  }
  auto pendingComponents = deserializeVisualComponents(
      remappedPayload["visual"], guiFactory, pastedCircuit, pasteOffset, scene);
  auto pendingWires =
      deserializeVisualWires(remappedPayload["visual"], pasteOffset, true);

  if (pendingComponents.empty() && pendingWires.empty())
    return false;

  scene.clearSelection();

  const bool hasWires      = !pendingWires.empty();
  const bool hasComponents = !pendingComponents.empty();
  addVisualComponents(scene, std::move(pendingComponents), true);
  addVisualWires(scene, scene.getWireManager(), std::move(pendingWires), true);
  if (hasComponents)
    scene.getWireManager().refreshPortAnchors();

  scene.getWireManager().calculateJunctions();
  if (!hasWires)
    scene.updateSceneAfterEdit();
  return true;
}

bool DiagramSceneSerializer::removeSelection(const nlohmann::json& payload)
{
  if (!payload.is_object() || !payload.contains("visual")
      || !payload["visual"].is_object()) {
    return false;
  }

  std::vector<QGraphicsItem*>        itemsToDelete;
  std::unordered_set<QGraphicsItem*> queuedItems;

  auto queueItem = [&](const nlohmann::json& itemJson,
                       const ItemCategory    expectedCategory) {
    auto* item = scene.findGraphicalItemByUiId(requiredUiId(itemJson));
    if (!item || !category_cast<GraphicalItem>(item, expectedCategory))
      return false;

    if (queuedItems.insert(item).second)
      itemsToDelete.push_back(item);
    return true;
  };

  if (const auto visualComponents = payload["visual"].find("components");
      visualComponents != payload["visual"].end() && visualComponents->is_array()) {
    for (const auto& compJson : *visualComponents) {
      if (!queueItem(compJson, ItemCategory::Component))
        return false;
    }
  }

  if (const auto visualWires = payload["visual"].find("wires");
      visualWires != payload["visual"].end() && visualWires->is_array()) {
    for (const auto& wireJson : *visualWires) {
      if (!queueItem(wireJson, ItemCategory::WireSegment))
        return false;
    }
  }

  if (itemsToDelete.empty())
    return false;

  scene.removeItems(itemsToDelete);
  return true;
}

}  // namespace SILICON::ui
