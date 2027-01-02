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

#include <array>
#include <ranges>
#include <span>
#include <unordered_set>

#include <core/component.hpp>
#include <nlohmann/json.hpp>

#include <ui/circuit/diagram/componentResize.hpp>
#include <ui/circuit/diagram/enums.hpp>
#include <ui/circuit/diagram/graphicalItem.hpp>
#include <ui/circuit/diagram/portGeometry.hpp>
#include <ui/circuit/diagram/scene/diagramScene.hpp>

#include <QLineF>
#include <QPoint>
#include <QRect>

namespace SILICON::ui {
using namespace SILICON::core;

enum class PropertyEditor { Automatic, Multiline };

/** GUI-only preferences, separate from semantic property declarations. */
struct PropertyPresentation {
  bool                                         hidden   = false;
  bool                                         advanced = false;
  PropertyEditor                               editor   = PropertyEditor::Automatic;
  std::function<QString(const PropertyValue&)> formatValue{};
};

/** Editable UI parameters derived from stored properties, never serialized. */
struct NumericPropertyParameter {
  std::string key;
  QString     label;
  QString     description;
  double      value;
  double      minimum;
  double      maximum;
  int         decimals = 0;
  QString     suffix;
};

using PortPair = std::pair<QString, QPoint>;

class GUIComponentFactory;

/**
 * @class Port
 * @brief Represents a connection point on a component.
 *
 * Port is a QGraphicsItem that represents an input or output
 * connection point on a graphical component. It connects to
 * its parent component via a visible line and provides collision
 * detection for wire connections.
 */
class Port : public QGraphicsItem {
  friend class GraphicalComponent;

private:
  /** @brief Port index in the port list */
  unsigned int index;

  /** @brief Position relative to component center */
  QPoint position;

  /** @brief Visual line connecting to component */
  QGraphicsLineItem* line = nullptr;

  /** @brief Port name */
  QString name;

  /** @brief Number of wires represented by this port */
  unsigned int size = 1;

  /** @brief Direction of the connecting line from port to component */
  PortSide side = PortSide::RIGHT;

  /** @brief Whether to write the port name on the component */
  bool printName = false;

  /** @brief Distance from the component edge to the port name */
  qreal labelInset = DiagramScene::GRID_SIZE / 2.0;

  /** @brief Whether the net associated with this port has an error */
  bool inputAssignmentError = false;

  [[nodiscard]] QTransform labelTransform(const QRectF& rect, bool insideShape) const;
  void                     prepareBoundsChange();

public:
  /**
   * @brief Constructs a port.
   * @param index The port index
   * @param position Position relative to component
   * @param name The port/bus name
   * @param printName Whether to print the port name on the component
   * @param parent Optional parent graphics item
   */
  Port(unsigned int index, QPoint position, QString name, bool printName = false,
       QGraphicsItem* parent = nullptr);

  /** @brief Paints port names, bus markers, and input assignment errors. */
  void paint(QPainter* painter, const QStyleOptionGraphicsItem* option,
             QWidget* widget) override;

  /** @brief Gets visual bounds, including port labels and stroked markers. */
  QRectF boundingRect() const override;

  /** @brief Gets the port index */
  unsigned int getIndex() const { return this->index; }

  /** @brief Gets the port position */
  QPoint getPosition() const { return this->position; }

  /** @brief Gets the physical stem from endpoint to component in port coordinates. */
  [[nodiscard]] QLineF connectionLine() const;

  /** @brief Gets the port name */
  [[nodiscard]] QString getName() const { return this->name; }

  /** @brief Gets the port bus size */
  unsigned int getSize() const { return this->size; }

  /** @brief Gets the port line direction */
  PortSide getDirection() const { return this->side; }

  /** @brief Sets the port bus size */
  void setSize(unsigned int newSize);

  /** @brief Sets the inset of the port name inside the component body. */
  void setLabelInset(qreal inset);

  /** @brief Marks whether this port failed input assignment during simulation setup */
  void setInputAssignmentError(bool failed);

  /**
   * @brief Sets the connecting line.
   * @param line The line item
   */
  void setLine(QGraphicsLineItem* line);

  /**
   * @brief Gets the collision rectangle for wire detection.
   * @return Physical line bounds with clearance around the connection point
   */
  [[nodiscard]] QRectF collisionRect() const;
};

/**
 * @class GraphicalComponent
 * @brief Base class for graphical circuit components.
 *
 * GraphicalComponent is the base class for all visually rendered
 * circuit components in the diagram. It manages the component
 * shape, input/output ports, rotation, and property editing.
 *
 * Ports are positioned relative to the component and can be
 * automatically detected via alpha-scanning the shape image.
 *
 * @see GraphicalLogicComponent
 * @see Port
 */
class GraphicalComponent : public GraphicalItem {
  Q_OBJECT
  friend class Port;

public:
  /** @brief Properties exposed by graphical and simulation components alike. */
  [[nodiscard]] virtual const PropertyMap& getProperties() const;
  [[nodiscard]] virtual std::optional<PropertyValue>
  getProperty(std::string_view key) const;
  [[nodiscard]] virtual PropertyPresentation
               propertyPresentation(std::string_view key) const;
  virtual void applyProperty(std::string_view key, const PropertyValue& value);
  /** Apply a compound edit without re-running an interactive selection action. */
  virtual void                                 applyProperties(const PropertyMap& values);
  [[nodiscard]] virtual PropertyDefinitionView propertyDefinitions() const;
  [[nodiscard]] virtual std::vector<NumericPropertyParameter> propertyParameters() const;
  /** Preferred panel order for stored properties and derived parameters. */
  [[nodiscard]] virtual std::vector<std::string> propertyDisplayOrder() const
  {
    return {};
  }
  /** Optional component-owned preview; the parent owns the returned widget. */
  [[nodiscard]] virtual QWidget* createPropertyPreview(QWidget* parent) const
  {
    return nullptr;
  }
  /** Translate a parameter edit into stored property changes without applying it. */
  [[nodiscard]] virtual PropertyMap parameterChanges(std::string_view key,
                                                     double           value) const;

signals:
  /** Editor fields or derived information changed, independently of component size. */
  void propertiesChanged();

public:
  /** @brief Annotations remain selectable but do not obstruct placement or routing. */
  [[nodiscard]] virtual bool participatesInCollisions() const { return true; }

  /** Opt in to shared handles and translate a requested local size into properties. */
  [[nodiscard]] virtual std::span<const ResizeHandle> resizeHandles() const { return {}; }
  [[nodiscard]] virtual QRectF                        resizeBounds() const
  {
    return boundingRectWithoutMargins();
  }
  [[nodiscard]] virtual PropertyMap resizedProperties(QSizeF size, ResizeHandle handle,
                                                      const PropertyMap& initial);
  [[nodiscard]] std::optional<ResizeHandle> resizeHandleAt(QPointF localPos) const;
  [[nodiscard]] bool                        resizeHandlesVisible() const;
  [[nodiscard]] ComponentResizeState        resizeState() const;
  void applyResizeState(const ComponentResizeState& state);
  void modeChanged(InteractionMode mode) override;

  /** @brief Prepares a geometry edit and checks its final bounds on the event loop. */
  void prepareSceneBoundsChange();

  /**
   * @brief Gets the collision rectangle extended for wire connections.
   * @return Collision rectangle including ports
   */
  [[nodiscard]] QRectF collisionRectForWires() const;
  [[nodiscard]] virtual QPainterPath wireCollisionShape() const;

protected:
  /**
   * @brief Sets the component shape graphics item.
   * @param shape The shape item
   */
  void setItemShape(QGraphicsItem* shape);

  /** @brief Gets the component shape */
  [[nodiscard]] QGraphicsItem* getItemShape() const { return itemShape; }

  /** @brief Gets bounding rectangle with selection margin */
  [[nodiscard]] QRectF boundingRect() const override;

  /** @brief Gets bounding rectangle without margins */
  [[nodiscard]] QRectF boundingRectWithoutMargins() const;

  /**
   * @brief Paints the component (selection outline).
   */
  void paint(QPainter* painter, const QStyleOptionGraphicsItem* option,
             QWidget* widget) override;

  /** @brief Gets physical body and port line bounds for drag/drop. */
  [[nodiscard]] QRectF getCollisionRect() const override;

  /** @brief Components can rotate by default */
  [[nodiscard]] bool canRotate() const override { return true; }

  QVariant itemChange(GraphicsItemChange change, const QVariant& value) override;

  /**
   * @brief Handles double-clicks not consumed by a component-specific action.
   */
  void mouseDoubleClickEvent(QGraphicsSceneMouseEvent* event) override;
  void hoverMoveEvent(QGraphicsSceneHoverEvent* event) override;
  void hoverLeaveEvent(QGraphicsSceneHoverEvent* event) override;

  /** @brief Queues document navigation for a left double-click in normal mode. */
  bool openDocumentOnDoubleClick(QGraphicsSceneMouseEvent* event,
                                 const std::string&        path);

  /** @brief Input connection ports */
  std::vector<Port*> inputPorts;

  /** @brief Output connection ports */
  std::vector<Port*> outputPorts;

  /**
   * @brief Creates the connecting line from port to shape.
   * @param port The port to connect
   */
  void setPortLine(Port* port);

  bool boundsUpdatePending = false;

  /** @brief Whether to scan shape alpha for port placement */
  bool scanShape = false;

  /** @brief Whether to print port names */
  bool printPortNames = false;

  /** @brief Removes existing input/output ports and their line items */
  void clearPorts();

protected:
  explicit GraphicalComponent(ItemCategory category, QGraphicsItem* shape,
                              QGraphicsItem* parent = nullptr, bool scanShape = false);

public:
  explicit GraphicalComponent(QGraphicsItem* shape, QGraphicsItem* parent = nullptr,
                              bool scanShape = false);

  /**
   * @brief Rotates the component by 90 degrees.
   */
  void rotate();

  /**
   * @brief Sets input and output ports.
   *
   * @param busToPortInputs Vector of (name, position) pairs for inputs
   * @param busToPortOutputs Vector of (name, position) pairs for outputs
   */
  virtual void setPorts(const std::vector<PortPair>& busToPortInputs,
                        const std::vector<PortPair>& busToPortOutputs);

  /** @brief Borrows input ports; copy before replacing the component ports. */
  [[nodiscard]] const std::vector<Port*>& getInputPorts() const { return inputPorts; };

  /** @brief Borrows output ports; copy before replacing the component ports. */
  [[nodiscard]] const std::vector<Port*>& getOutputPorts() const { return outputPorts; };

  /**
   * @brief Borrows every port, inputs first, without copying or deduplicating.
   * @note Replacing ports invalidates the view. The component must outlive it.
   */
  [[nodiscard]] auto getPorts() const
  {
    return std::array{std::span<Port* const>(inputPorts),
                      std::span<Port* const>(outputPorts)}
           | std::views::join;
  }

  /**
   * @brief Gets the component type name for serialization.
   * @return String representing the component type
   */
  [[nodiscard]] virtual std::string getTypeName() const;

  /**
   * @brief Serializes the component to JSON.
   * @return JSON object with position, rotation, and type
   */
  [[nodiscard]] virtual nlohmann::ordered_json serialize() const;

  /**
   * @brief Loads subclass-specific serialized state.
   * @param j JSON object previously produced by serialize()
   */
  virtual void loadSerializedState(const nlohmann::json& j);

  /**
   * @brief Deserializes a component from JSON using the factory.
   * @param j JSON object
   * @param factory Component factory for creating instances
   * @return Unique pointer to deserialized component
   */
  static std::unique_ptr<GraphicalComponent> deserialize(const nlohmann::json& j,
                                                         GUIComponentFactory&  factory);

private:
  /** @brief Reuses a shape image while building a batch of port lines. */
  void setPortLine(Port* port, QImage& shapeImage);

  /**
   * @brief Projects a port stem onto the first non-transparent pixel along its side.
   *
   * @param image Image to scan
   * @param side Side from which to start scanning
   * @param imageOrigin Position of the raster's top-left pixel in shape coordinates
   * @param projection Projection onto the geometric edge
   * @return The stem endpoint in shape coordinates, falling back to the geometric edge
   */
  static QPoint scanImage(const QImage& image, PortSide side, QPoint imageOrigin,
                          QPoint projection);

  /** @brief The visual shape item */
  QGraphicsItem* itemShape = nullptr;
};

}  // namespace SILICON::ui
