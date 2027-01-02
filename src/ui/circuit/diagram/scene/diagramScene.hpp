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

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <QCursor>
#include <QGraphicsScene>
#include <QGraphicsSceneMouseEvent>
#include <QGraphicsView>
#include <QKeyEvent>
#include <QList>
#include <QPainter>
#include <QPair>
#include <QRect>
#include <QStringList>
#include <QUndoStack>
#include <algorithm>
#include <ranges>

#include <nlohmann/json.hpp>

#include <core/circuit.hpp>
#include <core/component.hpp>
#include <core/siliconWaveform.hpp>

#include <ui/circuit/diagram/componentResize.hpp>
#include <ui/circuit/diagram/grid.hpp>
#include <ui/circuit/diagram/scene/diagramSceneEdit.hpp>
#include <ui/circuit/diagram/wireManager.hpp>
#include <ui/circuit/editor/componentSearchBox.hpp>

namespace SILICON::project {
class DocumentStore;
}

namespace SILICON::ui {
using namespace SILICON::core;
using namespace SILICON::waveform;

class DiagramSceneSerializer;
class DiagramSceneSimulationController;
class DocumentNavigator;
class GraphicalComponent;
class Port;
class GraphicalWire;
class GraphicalItem;
class GraphicalWireSegment;
class InteractiveWireRouter;
struct RoutedSegment;
class GUIComponentFactory;
class SceneLoadPlan;

struct NetConnection {
  unsigned int           width = 1;
  std::vector<Port*>     affectedPorts;
  std::optional<QString> error;

  /** @brief Returns whether this net has no connection error. */
  [[nodiscard]] bool isValid() const { return !error.has_value(); }
};

struct ConnectionReport {
  std::vector<NetConnection> nets;
  std::vector<std::string>   connectivityWarnings;
  bool                       hasWiredLinks = false;
  /** @brief Returns whether every net in the report has no connection error. */
  [[nodiscard]] bool valid() const
  {
    return std::ranges::all_of(nets, [](const auto& net) { return net.isValid(); });
  }
};

/**
 * @class DiagramScene
 * @brief Graphics scene for the circuit diagram editor.
 *
 * DiagramScene extends QGraphicsScene to provide an interactive
 * circuit diagram editor. It manages component placement,
 * wire drawing, and various interaction modes for
 * editing and simulation.
 *
 * The scene integrates with WireManager for wire topology
 * and uses ComponentSearchBox (CSB) for component selection.
 * It maintains an underlying Circuit model and uses a Simulator
 * for logic simulation.
 *
 * @see GraphicalComponent
 * @see GraphicalWireSegment
 * @see WireManager
 * @see Circuit
 * @see Simulator
 */
class DiagramScene : public QGraphicsScene {
  Q_OBJECT
public:
  /**
   * @enum InteractionMode
   * @brief Operating modes for the diagram scene.
   */
  enum class InteractionMode {
    NORMAL_MODE,            /**< Default editing mode */
    PAN_MODE,               /**< Panning the view */
    WIRE_CREATION_MODE,     /**< Drawing a new wire */
    COMPONENT_PLACING_MODE, /**< Placing a component after selection */
    SIMULATION_MODE         /**< Interactive simulation */
  };

  /**
   * @brief Constructs a diagram scene.
   * @param parent Optional parent object
   */
  explicit DiagramScene(QObject* parent = nullptr);

  /** @brief Grows the workspace in quantized steps to include scene coordinates. */
  void expandSceneBounds(const QRectF& bounds);

  void setDocumentStore(const SILICON::project::DocumentStore* documents) noexcept;
  [[nodiscard]] const SILICON::project::DocumentStore* documentStore() const noexcept;
  void setCircuitResolver(const CircuitResolver* resolver) noexcept;
  [[nodiscard]] const CircuitResolver* circuitResolver() const noexcept;
  void setUndoStack(QUndoStack* stack) noexcept { undoStack = stack; }
  void setDocumentNavigator(DocumentNavigator* navigator) noexcept
  {
    documentNavigator = navigator;
  }
  [[nodiscard]] DocumentNavigator* getDocumentNavigator() const noexcept
  {
    return documentNavigator;
  }

  /**
   * @brief Sets the interaction mode.
   * @param mode The new mode
   */
  void setInteractionMode(InteractionMode mode);

  /**
   * @brief Cancels the active transient interaction, returning to normal editing.
   * @return True when there was an interaction to cancel
   */
  bool cancelCurrentInteraction();

  /** Shared resize transaction; component hooks supply the property changes. */
  bool beginComponentResize(GraphicalComponent* component, ResizeHandle handle,
                            QPointF scenePos);
  void updateComponentResize(QPointF scenePos);
  void finishComponentResize();
  void cancelComponentResize();
  [[nodiscard]] bool isResizingComponent() const { return componentResize.uiId != 0; }

  /**
   * @brief Gets the current interaction mode.
   * @return Current mode
   */
  [[nodiscard]] InteractionMode getInteractionMode() const
  {
    return currentInteractionMode;
  }

  /**
   * @brief Gets the component currently being placed.
   * @return Pointer to component or nullptr
   */
  [[nodiscard]] GraphicalComponent* getComponentToBeDrawn() const;

  /**
   * @brief Returns whether a wire currently has a starting endpoint and is being
   * routed.
   */
  [[nodiscard]] bool isWireCreationInProgress() const
  {
    return wireSegmentToBeDrawn != nullptr;
  }

  /**
   * @brief Shows the component search box at a position.
   * @param pos Position to show the search box
   */
  void showCSB(QPointF pos);

  /**
   * @brief Clears the wire being drawn.
   */
  void clearWireShadow();

  /**
   * @brief Shows the component shadow at cursor position.
   */
  void setComponentShadow();

  /**
   * @brief Clears the component shadow.
   */
  void clearComponentShadow();

  /**
   * @brief Adds a component to the scene.
   * @param component The component to add
   * @param pos Position to place the component
   */
  void addComponent(GraphicalComponent* component, QPointF pos);

  /**
   * @brief Begins placing a component and applies its initial properties first.
   * @param typeName The component type name
   * @param showSearchBox Whether entering placement mode should show quick search
   * @param initialProperties Properties to apply to the graphical component
   */
  void placeComponent(std::string_view typeName, bool showSearchBox = true,
                      const PropertyMap& initialProperties = {});

  /**
   * @brief Snaps a point to the grid.
   * @param point The point to snap
   * @return Snapped point
   */
  static QPoint snapToGrid(QPointF point);

  /** @brief Remembers a user IO orientation edit for subsequent placements. */
  void rememberIoPlacementOrientation(const Component& component);

  /** @brief Snaps one scene coordinate to the grid. */
  static int snapToGrid(qreal value);

  /** @brief Grid cell size in scene units */
  static constexpr int GRID_SIZE = SILICON::ui::GRID_SIZE;

  [[nodiscard]] QUndoStack*        getUndoStack() const { return undoStack; }
  [[nodiscard]] WireManager&       getWireManager() { return wireManager; }
  [[nodiscard]] const WireManager& getWireManager() const { return wireManager; }
  /**
   * @brief Starts dragging the wire handle hit at a local position.
   * @param segment Segment whose handle is being dragged.
   * @param scenePos Initial mouse position in scene coordinates.
   * @param localPos Hit-test position in segment coordinates.
   * @return True if a handle can be dragged in the current interaction mode.
   */
  bool beginWireDrag(GraphicalWireSegment* segment, QPointF scenePos, QPointF localPos);
  /** @brief Previews the active segment drag at the given scene position. */
  void updateWireDrag(GraphicalWireSegment* segment, QPointF scenePos);
  /** @brief Commits the active segment drag and records its undo command. */
  void finishWireDrag(GraphicalWireSegment* segment);
  /** @brief Restores original wire routes and clears the active wire drag. */
  void cancelWireDrag();
  /** @brief Returns whether the segment owns the active wire drag. */
  [[nodiscard]] bool isDraggingWire(const GraphicalWireSegment* segment) const;
  /** @brief Commits the component gesture and returns its before and after wire routes.
   */
  [[nodiscard]] std::vector<WireRouteChange> finishComponentDrag();
  /**
   * @brief Applies recorded wire routes and rebuilds connectivity.
   * @param changes Before and after snapshots to apply.
   * @param useAfter True applies the after state; false applies the before state.
   * @param endpointEdit Reserved topology snapshot; currently unused.
   */
  void applyWireRouteChanges(std::span<const WireRouteChange> changes, bool useAfter,
                             const WireEndpointEdit& endpointEdit = {});
  /**
   * @brief Applies recorded item positions and wire routes and rebuilds connectivity.
   * @param moves Before and after snapshots to apply.
   * @param wires Wire route snapshots accompanying the item moves.
   * @param useAfter True applies the after state; false applies the before state.
   * @param topology Reserved topology snapshot; currently unused.
   */
  void applyItemMoves(std::span<const ItemPositionChange> moves,
                      std::span<const WireRouteChange> wires, bool useAfter,
                      const WireEndpointEdit& topology = {});
  [[nodiscard]] std::shared_ptr<Circuit> getCircuit() const { return circuit; }

  /** @brief Replaces the derived topology cache. */
  void setCircuit(std::shared_ptr<Circuit> newCircuit)
  {
    circuit = std::move(newCircuit);
  }

  /** @brief Installs an authoritative circuit. */
  void setDocumentCircuit(std::shared_ptr<Circuit> newCircuit, bool hasVisual = true);
  [[nodiscard]] bool hasVisualDiagram() const noexcept { return visualDiagramAvailable; }

  /**
   * @brief Enables or disables user-triggered IO interactions in simulation mode.
   * @param enabled True to allow clicks on interactive IO components
   */
  void setIoInteractionsEnabled(bool enabled);

  /** @brief Enables reusable-circuit boundary I/O editing for the scene. */
  void setSubcircuitDocumentMode(bool enabled) { subcircuitDocumentMode = enabled; }

  /** @brief Returns true when subcircuit-only graphical tools may be placed. */
  [[nodiscard]] bool isSubcircuitDocumentMode() const { return subcircuitDocumentMode; }

  /**
   * @brief Serializes the full editor scene to JSON.
   *
   * @anchor diagramscene_serialization_format
   * This format wraps the core logical circuit serialization from
   * @ref core_serialization_format and adds the visual data needed to rebuild the
   * editor scene exactly as drawn.
   *
   * The payload contains:
   * - `circuit`: the logical circuit model serialized by Circuit::serialize()
   * - `visual.components[]`: graphical component state such as `type`, `position`,
   *   `rotation`, and `vertexId`
   * - `visual.wires[]`: graphical wire routing data such as `points` and `wireId`
   *
   * `vertexId` links each graphical logic item back to the corresponding core
   * component vertex inside `circuit`. `wireId` keeps multiple wire segments attached
   * to the same logical wire/bus after deserialization.
   *
   * Unlike clipboard payloads, the persisted scene format does not retain runtime
   * `uiId` values because they are editor-local identifiers rather than stable file
   * data.
   *
   * @return JSON string representation of the scene
   */
  [[nodiscard]] std::string serialize() const;

  /**
   * @brief Serializes the selected components and wire segments for clipboard use.
   *
   * The returned JSON is an intermediate representation: callers choose the transport
   * encoding, such as BSON for clipboard operations.
   *
   * This payload is derived from @ref diagramscene_serialization_format rather than
   * being a separate file format. It keeps the same `circuit` plus `visual` split, but
   * limits the payload to the selected fragment, adds an `origin` used for paste
   * placement, and retains `uiId` values because clipboard, undo, and delete flows
   * match runtime scene items by those identifiers.
   *
   * @note Uses serializeItems internally
   *
   * @return JSON payload containing selected visual items and related core component
   * state
   */
  [[nodiscard]] nlohmann::ordered_json serializeSelection() const;

  /**
   * @brief Serializes arbitrary scene items using the internal selection payload
   * format.
   *
   * The returned object follows the clipboard payload described in
   * serializeSelection(), which in turn is a scene-fragment variant of
   * @ref diagramscene_serialization_format.
   *
   * @param sceneItems Items to serialize
   * @return JSON payload containing the provided items and related core component state
   */
  [[nodiscard]] nlohmann::ordered_json
  serializeItems(const std::vector<QGraphicsItem*>& sceneItems) const;

  [[nodiscard]] GraphicalItem* findGraphicalItemByUiId(uint64_t uiId) const;
  void                         registerGraphicalItem(GraphicalItem* item);
  void                         unregisterGraphicalItem(GraphicalItem* item);
  [[nodiscard]] bool itemCollisionChecksEnabled() const { return isItemCollisionEnabled; }
  void setItemCollisionChecksEnabled(bool enabled) { isItemCollisionEnabled = enabled; }
  /** @brief Returns whether the component participates in an active component or mixed
   * drag. */
  [[nodiscard]] bool isDraggingComponent(const GraphicalComponent* component) const;
  /** @brief Returns whether a wire was attached to the component when its drag began. */
  [[nodiscard]] bool isWireAttachedToDraggedComponent(const GraphicalComponent* component,
                                                      const GraphicalWire* wire) const;
  /** @brief Returns whether the selection includes a wire and a component, or multiple
   * wires. */
  [[nodiscard]] bool hasWireGroupSelection() const;
  /** @brief Commits a mixed selection drag and returns topology and net changes for undo.
   */
  [[nodiscard]] WireEndpointEdit finishMixedDrag();

  /**
   * @brief Deserializes a full scene from JSON.
   *
   * Expects the payload documented in @ref diagramscene_serialization_format.
   *
   * @param jsonStr JSON string
   * @param guiFactory Factory for creating graphical components
   * @param coreRegistry Registry for creating core components
   */
  void deserialize(const std::string& jsonStr, GUIComponentFactory& guiFactory,
                   const ComponentRegistry& coreRegistry);

  /**
   * @brief Deserializes a scene payload into a detached plan.
   *
   * Keeps the current drawing intact when the payload is malformed: nothing is
   * cleared and no item is added to the scene until @ref applyDeserialize runs.
   *
   * @param jsonStr JSON string to load
   * @param guiFactory Factory for graphical component construction
   * @param coreRegistry Registry for core component construction
   * @return A detached plan consumed by @ref applyDeserialize
   */
  [[nodiscard]] std::shared_ptr<SceneLoadPlan>
  prepareDeserialize(const std::string& jsonStr, GUIComponentFactory& guiFactory,
                     const ComponentRegistry& coreRegistry);
  [[nodiscard]] std::shared_ptr<SceneLoadPlan>
  prepareDeserialize(const std::string& jsonStr);

  /**
   * @brief Replaces the scene contents with a prepared plan.
   * The scene must use the document store and resolver used to prepare the plan.
   *
   * @param plan Plan produced by @ref prepareDeserialize, consumed by this call
   */
  void applyDeserialize(std::shared_ptr<SceneLoadPlan> plan);

  /** Replaces the scene with an autoplaced view of an existing core circuit. */
  bool loadCircuit(std::shared_ptr<Circuit> circuit, GUIComponentFactory& guiFactory,
                   QWidget* progressParent = nullptr);
  bool loadCircuit(std::shared_ptr<Circuit> circuit, QWidget* progressParent = nullptr);

  /**
   * @brief Inserts a clipboard selection payload into the current scene.
   *
   * The payload's top-left origin is mapped to @p targetOrigin. Inserted items are
   * selected and reconnected through the scene's wire topology.
   *
   * The payload format is the scene-fragment clipboard form documented in
   * serializeSelection(), derived from @ref diagramscene_serialization_format.
   *
   * @param payload Decoded clipboard payload
   * @param guiFactory Factory for creating graphical components
   * @param coreRegistry Registry for creating core components
   * @param targetOrigin Scene position where the payload origin should be placed
   * @param isPaste True iff is called by a paste action, remaps items ids
   * @return True when any item was inserted
   */
  bool insertSelection(const nlohmann::json& payload, GUIComponentFactory& guiFactory,
                       const ComponentRegistry& coreRegistry, QPointF targetOrigin,
                       bool isPaste = false);
  bool insertSelection(const nlohmann::json& payload, QPointF targetOrigin,
                       bool isPaste = false);

  /**
   * @brief Removes the given scene items and refreshes the logical topology.
   *
   * Callers should pass only top-level user-editable items.
   */
  void removeItems(const std::vector<QGraphicsItem*>& sceneItems);

  /**
   * @brief Automatically places components and reroutes wires.
   *
   * The scene preserves its authoritative logical circuit when available, computes
   * component positions with OGDF, and replaces WireManager's graphical wire segments
   * with libavoid-routed paths carrying the original buses. The complete candidate set
   * is compared while a cancellable progress dialog is shown.
   */
  bool autoPlaceCircuit(QWidget* progressParent = nullptr);

  /**
   * @brief Removes items matching a serialized selection payload from the current
   * scene.
   *
   * Matching is performed against the same visual serialization used for clipboard and
   * undo operations.
   *
   * @param payload Serialized selection payload
   * @return True when any matching item was removed
   */
  bool removeSelection(const nlohmann::json& payload);

  void clear(bool clearUndoStack = true, bool clearLogs = true);
  void updateSceneAfterEdit();

  /**
   * @brief Enables or disables simulation FST tracing.
   *
   * When enabled during simulation mode, the active simulator immediately starts
   * writing snapshots to the configured file. When enabled before entering simulation
   * mode, the writer is attached during simulation initialization.
   */
  void setFstTraceFile(std::optional<std::string> fileName);
  void setLiveTracingEnabled(bool enabled);

  [[nodiscard]] bool isFstTracingEnabled() const;

  /**
   * @brief Simulates the circuit using an edited input waveform.
   * @param duration Total waveform duration to simulate
   * @param inputSnapshots Input-only timestamped values ordered like waveform inputs
   */
  void simulateEditedWaveform(qulonglong duration, std::vector<Sample> inputSnapshots);
  [[nodiscard]] bool hasWaveformReplay() const;
  void openMemoryInspector(const Component_ptr& source = {});

  ~DiagramScene() override;

public slots:
  /**
   * @brief Hides the component search box.
   */
  void hideCSB();

  /**
   * @brief Handles input toggle events from GraphicalInput components.
   * @param targetBus The bus to update
   * @param value The value to set
   * @param source The component that triggered the change
   */
  void handleInputToggled(Bus targetBus, BusValue value, Component_weakPtr source);

  /** Returns the validity of the live scene connection report. */
  [[nodiscard]] bool calculateWiresForComponents();
  /** @brief Returns the cached connection report, refreshing it first when dirty. */
  const ConnectionReport& currentConnectionReport();
  /** @brief Marks connections dirty and schedules one refresh on the event loop. */
  void requestConnectionsRefresh();
  /** @brief Rebuilds the connection report, logical bindings, and visual error markers.
   */
  void refreshConnections();

signals:
  void visualDiagramChanged(bool available);
  /** @brief Trace extent, independent of recorded signal changes. */
  void waveformTraceTimeAdvanced(qulonglong time);
  void componentResized();
  void logsClearRequested();
  /**
   * @brief Emitted when the interaction mode changes.
   * @param mode The new mode
   */
  void modeChanged(InteractionMode mode);

  /**
   * @brief Emitted when interactive waveform signals should be rebuilt.
   * @param signalNames Ordered signal labels
   * @param inputCount Number of leading signals belonging to the input group
   * @param signalWidths Width of each signal in bits
   * @param editableInputCount Number of leading inputs accepting waveform edits
   */
  void waveformTraceReset(QStringList signalNames, int inputCount,
                          QList<int> signalWidths, int editableInputCount);

  /**
   * @brief Emitted when a completed simulation job produced multiple waveform states.
   * @param snapshots Ordered timestamp and signal-value snapshots
   */
  void waveformTraceSnapshots(QList<QPair<qulonglong, std::vector<BusValue>>> snapshots);

  /** @brief Live samples, retained as a rolling history by the waveform viewer. */
  void
  waveformLiveTraceSnapshots(QList<QPair<qulonglong, std::vector<BusValue>>> snapshots);

private:
  /**
   * @brief Draws the background grid.
   */
  void drawBackground(QPainter* painter, const QRectF& rect) override;

  /**
   * @brief Draws helper items on the scene foreground
   */
  void drawForeground(QPainter* painter, const QRectF& rect) override;

  void  initializeSceneBounds(qreal expansionStep);
  qreal sceneExpansionStep = 0;

  /**
   * @brief Internal method to set mode with force option.
   */
  void setInteractionMode(InteractionMode newMode, bool force);

  /**
   * @brief Lifecycle helper methods for interaction modes.
   */
  [[nodiscard]] bool isWireCompletionPoint(QPointF scenePoint) const;
  /** @brief Updates the route preview for the wire being drawn toward a scene position.
   */
  void updateWirePreview(QPointF scenePoint);
  void finalizeWireCreation();
  void enterComponentPlacingMode();
  void exitComponentPlacingMode();
  bool enterSimulationMode();
  void exitSimulationMode();

  /** @brief Opens the simulation debugger menu. */
  void contextMenuEvent(QGraphicsSceneContextMenuEvent* event) override;

  /**
   * @brief Handles mouse movement for wire/component dragging.
   */
  void mouseMoveEvent(QGraphicsSceneMouseEvent* mouseEvent) override;

  /**
   * @brief Handles mouse press for wire drawing and component placement.
   */
  void mousePressEvent(QGraphicsSceneMouseEvent* mouseEvent) override;

  /** Select only the clicked component or wire after its drag handling finishes. */
  void mouseReleaseEvent(QGraphicsSceneMouseEvent* mouseEvent) override;

  /**
   * @brief Handles key presses for mode changes.
   */
  void keyPressEvent(QKeyEvent* event) override;

  /** @brief Current interaction mode */
  InteractionMode currentInteractionMode = InteractionMode::NORMAL_MODE;

  /** @brief Whether reusable-circuit boundary I/O editing is enabled. */
  bool subcircuitDocumentMode = false;

  const SILICON::project::DocumentStore* documents         = nullptr;
  const CircuitResolver*                 resolver          = nullptr;
  QUndoStack*                            undoStack         = nullptr;
  DocumentNavigator*                     documentNavigator = nullptr;

  struct ComponentResizeTransaction {
    uint64_t             uiId   = 0;
    ResizeHandle         handle = ResizeHandle::Right;
    ComponentResizeState before;
    QRectF               bounds;
    QTransform           fromScene;
    QPointF              start;
    QPointF              anchorInParent;
  } componentResize;

  /** @brief Component being placed (shadow) */
  GraphicalComponent* componentToBeDrawn = nullptr;

  /** @brief Last user-edited orientations, kept only for this editor session. */
  std::string lastInputOrientation  = "RIGHT";
  std::string lastOutputOrientation = "LEFT";

  /** @brief Suppresses the quick search popup for catalog-driven placement. */
  bool suppressNextComponentSearch = false;

  /** @brief Wire segment being drawn */
  GraphicalWireSegment* wireSegmentToBeDrawn  = nullptr;
  bool                  wirePreviewRouteValid = true;

  /** @brief Component search box */
  ComponentSearchBox* csb = nullptr;

  /** @brief Wire manager for wire topology */
  WireManager      wireManager;
  ConnectionReport connectionReport;
  bool             connectionReportDirty      = true;
  bool             refreshingConnections      = false;
  bool             connectionRefreshScheduled = false;
  /** @brief Inspects the combined wire group for width and driver compatibility. */
  [[nodiscard]] NetConnection
  inspectConnection(const std::vector<GraphicalWire*>& wires) const;

  /** @brief Creates a router snapshot from current components, routes, and electrical
   * vertices. */
  [[nodiscard]] std::unique_ptr<InteractiveWireRouter> makeInteractiveRouter() const;
  /** @brief Resolves a scene position to a nearby port, wire, or grid point. */
  [[nodiscard]] QPointF resolveWireTarget(QPointF scenePoint) const;
  /** @brief Captures selected component positions, attached wires, and routing geometry.
   */
  void beginComponentDrag();
  /** @brief Previews component moves and restores the last valid positions if routing
   * fails. */
  void updateComponentDrag();
  /** @brief Restores original component positions and wire geometry. */
  void cancelComponentDrag();
  /** @brief Captures item positions, attached wires, and topology for a mixed selection
   * drag. */
  void beginMixedDrag();
  /** @brief Validates mixed selection movement and retains the last valid positions. */
  void updateMixedDrag();
  /** @brief Restores original item positions and clears the mixed drag state. */
  void cancelMixedDrag();
  struct RouteEditState;
  /** @brief Applies preview routes while recording original geometry in the edit state.
   */
  void applyRoutingPreview(const std::vector<RoutedSegment>& routes,
                           RouteEditState&                   state);

  struct RouteEditState {
    struct Contact {
      uint64_t            segmentId;
      bool                first;
      uint64_t            neighborId = 0;
      GraphicalComponent* component  = nullptr;
      Port*               port       = nullptr;
    };
    std::vector<std::pair<uint64_t, std::vector<QPointF>>> originals;
    WireManager*                                           manager = nullptr;
    std::vector<std::unique_ptr<WireManager::Edit>>        edits;
    std::vector<Contact>                                   contacts;
    std::map<uint64_t, WireManager::SegmentTopology>       topologyBefore;
    std::map<uint64_t, WireEndpointEdit::NetState>         netBefore;
    /** @brief Captures existing endpoint contacts, topology, and net identities for the
     * gesture. */
    void captureContacts(const DiagramScene& scene);
    /** @brief Records a segment's original route and creates its preview edit once. */
    void remember(WireManager& manager, GraphicalWireSegment* segment);
    /** @brief Cancels pending edits and restores original segment routes. */
    void cancel();
    /** @brief Commits pending segment edits as a batch and rebuilds changed topology. */
    void commit(WireManager& manager);
    /** @brief Returns before and after snapshots for routes changed during the gesture.
     */
    [[nodiscard]] std::vector<WireRouteChange> changes(const DiagramScene& scene) const;
  };

  struct ComponentDragState {
    std::unique_ptr<InteractiveWireRouter>               router;
    std::vector<std::pair<GraphicalComponent*, QPointF>> initialPositions;
    std::vector<std::pair<GraphicalComponent*, QPointF>> validPositions;
    std::unordered_map<const GraphicalComponent*,
                       std::unordered_set<const GraphicalWire*>>
                   attachedWires;
    RouteEditState routes;
  } componentDrag;

  struct MixedDragItem {
    GraphicalItem* item = nullptr;
    QPointF        originalPosition;
    QPointF        validPosition;
  };
  std::vector<MixedDragItem> mixedDrag;
  std::unordered_map<const GraphicalComponent*, std::unordered_set<const GraphicalWire*>>
                                                   mixedDragAttachedWires;
  std::map<uint64_t, WireManager::SegmentTopology> mixedDragTopologyBefore;
  std::map<uint64_t, WireEndpointEdit::NetState>   mixedDragNetBefore;

  struct WireDragState {
    GraphicalWireSegment*                  segment = nullptr;
    WireDragKind                           type    = WireDragKind::Bend;
    size_t                                 index   = 0;
    QPointF                                start;
    std::vector<QPointF>                   originalPoints;
    std::unique_ptr<InteractiveWireRouter> router;
    RouteEditState                         routes;
  } wireDrag;

  /** @brief Last placed component type for repeat placement */
  std::string lastPlacedComponentType;

  /** @brief Initial properties used when repeating placement of the last type. */
  PropertyMap lastPlacedComponentProperties;

  /** @brief Underlying logic circuit model */
  std::shared_ptr<Circuit> circuit;
  bool                     visualDiagramAvailable = true;

  /** @brief O(1) lookup table for runtime graphical items by stable UI id */
  std::unordered_map<uint64_t, GraphicalItem*> itemsByUiId;

  /** @brief Simulation lifecycle and trace management */
  std::unique_ptr<DiagramSceneSimulationController> simulationController;

  /** @brief Persistence and clipboard payload handling */
  std::unique_ptr<DiagramSceneSerializer> serializer;

  /** @brief Disabled while applying batch layouts that must not be rejected mid-move.
   */
  bool isItemCollisionEnabled = true;
};

/**
 * @brief Alias for DiagramScene::InteractionMode
 */
using InteractionMode = DiagramScene::InteractionMode;

}  // namespace SILICON::ui
