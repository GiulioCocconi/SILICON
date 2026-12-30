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

#include <QGraphicsItem>
#include <QPainter>
#include <QString>

#include <core/component.hpp>
#include <core/io.hpp>
#include <core/wire.hpp>
#include <ui/shell/themedSvgItem.hpp>

#include <string_view>

#include <ui/circuit/components/graphicalLogicComponent.hpp>
#include <ui/circuit/diagram/enums.hpp>
#include <ui/circuit/diagram/graphicalComponent.hpp>

namespace SILICON::ui {
using namespace SILICON::core;

/**
 * @class GraphicalConstant
 * @brief Displays a fixed-width value produced by an imported HDL netlist.
 */
class GraphicalConstant : public GraphicalLogicComponent {
  Q_OBJECT
public:
  explicit GraphicalConstant(QGraphicsItem* parent = nullptr);

  int type() const override { return SiliconTypes::CONSTANT; }

  void setComponent(const Component_ptr& component) override;

private:
  void setupCallbacks();
  void updateLayout();
  void updateLayout(const BusValue& value);
};

/**
 * @class GraphicalIO
 * @brief Abstract base class for all graphical Input and Output components.
 */
class GraphicalIO : public GraphicalLogicComponent {
  Q_OBJECT
protected:
  /**
   * @brief Constructs a GraphicalIO item.
   * @param category The category of the item (Input or Output).
   * @param component The underlying core logic component.
   * @param shape The visual QGraphicsItem representing the component.
   * @param parent Optional parent QGraphicsItem.
   * @param scanShape Whether to automatically scan the shape for port locations.
   */
  GraphicalIO(ItemCategory category, const Component_ptr& component, QGraphicsItem* shape,
              QGraphicsItem* parent = nullptr, bool scanShape = false);

  /**
   * @brief Safely retrieves the user-defined name of this component.
   * @return A QString containing the name, or an empty string if none is set.
   */
  [[nodiscard]] QString getComponentName() const;

  /** @brief Installs the callback that moves the IO port when orientation changes. */
  void installPortOrientationCallback();

  /** @brief Rebuilds the single IO port based on the current orientation property. */
  void updatePortOrientation();

  /** @brief Rebuilds the single IO port using an explicit orientation value. */
  void updatePortOrientation(std::string_view orientation);

  /** @brief Returns true when the IO port is currently placed above the shape. */
  [[nodiscard]] bool isPortOrientationUp() const;

  /** @brief Returns the label rectangle for the current orientation. */
  [[nodiscard]] QRectF componentNameRect(const QString& name) const;

public:
  /** Shared font sized in scene units to match both item bounds and PDF painting. */
  static inline const QFont UI_FONT = [] {
    QFont font(QStringLiteral("NovaMono"));
    font.setPixelSize(16);
    return font;
  }();

  /** @brief Returns the local port position for a proposed cardinal side. */
  [[nodiscard]] QPoint portPositionFor(PortSide side) const;

  /** @brief Returns local wire-obstacle bounds for a proposed port side. */
  [[nodiscard]] QRectF collisionRectForPortSide(PortSide side) const;

  /** @brief Persists and applies a cardinal port orientation. */
  void setPortOrientation(PortSide side);

  /**
   * @brief Called when the user clicks on the component during a live simulation.
   */
  virtual void handleSimulationClick() {}

  /**
   * @brief Applies the default starting value configured in the component's properties.
   */
  virtual void applyStartValue() = 0;

  /**
   * @brief Resets the visual state to its initial simulation state.
   */
  virtual void resetSimulationState() = 0;

  void setComponent(const Component_ptr& component) override;

signals:
  /**
   * @brief Emitted when an input component changes its state.
   * @param targetBus The bus that is being driven by this input.
   * @param value The new numerical value of the input.
   * @param source A weak pointer to the logic component that triggered the change.
   */
  void inputToggled(Bus targetBus, BusValue value, Component_weakPtr source);
};

/** @brief Boundary clock input with an autonomous simulation waveform. */
class GraphicalClock : public GraphicalIO {
public:
  explicit GraphicalClock(QGraphicsItem* parent = nullptr);
  int type() const override { return SiliconTypes::CLOCK_COMPONENT; }
  std::vector<NumericPropertyParameter> propertyParameters() const override;
  std::vector<std::string>              propertyDisplayOrder() const override;
  QWidget*    createPropertyPreview(QWidget* parent) const override;
  PropertyMap parameterChanges(std::string_view key, double value) const override;

  void   setComponent(const Component_ptr& component) override;
  void   applyStartValue() override;
  void   resetSimulationState() override;
  void   setState(State state);
  void   paint(QPainter* painter, const QStyleOptionGraphicsItem* option,
               QWidget* widget) override;
  QRectF boundingRect() const override;

private:
  void installNameCallback();

  static const QString& getOnShapePath()
  {
    static const QString path = ":/other_components/CLOCK_ON.svg";
    return path;
  }

  static const QString& getOffShapePath()
  {
    static const QString path = ":/other_components/CLOCK_OFF.svg";
    return path;
  }

  State skinState = State::LOW;
};

/**
 * @class GraphicalInput
 * @brief Represents a single-bit user-toggleable input switch in the UI.
 */
class GraphicalInput : public GraphicalIO {
  Q_OBJECT
public:
  static constexpr std::string_view COMPONENT_TYPE = "Input";

  explicit GraphicalInput(QGraphicsItem* parent = nullptr);

  /** @return The internal silicon type identifier for a single input. */
  int type() const override { return SiliconTypes::SINGLE_INPUT; }

  /** @return The standard string identifier for this component type. */
  [[nodiscard]] std::string getTypeName() const override
  {
    return std::string(COMPONENT_TYPE);
  }

  /**
   * @brief Retrieves the current state of the input.
   * @return State::HIGH if active, State::LOW otherwise.
   */
  State getState() const;

  /**
   * @brief Toggles the visual and logical state between HIGH and LOW.
   */
  void toggle();

  /**
   * @brief Explicitly sets the input state and updates visuals/simulation logic.
   * @param state The target state to set.
   */
  void setState(State state);

  void handleSimulationClick() override;
  void applyStartValue() override;
  void resetSimulationState() override;

  /** @brief Notifies the Qt framework that the bounding rect has changed. */
  void triggerGeometryChange() { prepareSceneBoundsChange(); }

  void paint(QPainter* painter, const QStyleOptionGraphicsItem* option,
             QWidget* widget) override;

private:
  State skinState = State::LOW;

  static const QString& getOnShapePath()
  {
    static const QString path = ":/other_components/input_on.svg";
    return path;
  }

  static const QString& getOffShapePath()
  {
    static const QString path = ":/other_components/input_off.svg";
    return path;
  }

  QRectF boundingRect() const override;
};

/**
 * @class GraphicalBusInput
 * @brief Represents a multi-bit user-editable data bus input in the UI.
 */
class GraphicalBusInput : public GraphicalIO {
  Q_OBJECT
public:
  static constexpr std::string_view COMPONENT_TYPE = "BusInput";

  explicit GraphicalBusInput(QGraphicsItem* parent = nullptr);

  int type() const override { return SiliconTypes::BUS_INPUT; }

  [[nodiscard]] std::string getTypeName() const override
  {
    return std::string(COMPONENT_TYPE);
  }

  void setComponent(const Component_ptr& component) override;

  /**
   * @brief Directly sets the numerical value of the bus.
   * @param value The value to apply (will be masked to fit bus width).
   */
  void setValue(const BusValue& value);

  /**
   * @brief Opens a dialog prompting the user to type in a new bus value.
   */
  void editValue();

  /**
   * @brief Synchronizes the UI visuals with the underlying logic component's state.
   */
  void refreshFromComponent();

  void handleSimulationClick() override;
  void applyStartValue() override;
  void resetSimulationState() override;
  void triggerGeometryChange() { prepareSceneBoundsChange(); }

  void paint(QPainter* painter, const QStyleOptionGraphicsItem* option,
             QWidget* widget) override;

private:
  BusValue currentValue{State::LOW};

  void   propagateCurrentValue();
  void   installPropertyCallbacks();
  QRectF boundingRect() const override;
};

/**
 * @class GraphicalOutputSingle
 * @brief Represents a single-bit display output in the UI (e.g., an LED indicator).
 */
class GraphicalOutputSingle : public GraphicalIO {
  Q_OBJECT
public:
  static constexpr std::string_view COMPONENT_TYPE = "Output";

  explicit GraphicalOutputSingle(QGraphicsItem* parent = nullptr);

  int type() const override { return SiliconTypes::SINGLE_OUTPUT; }

  [[nodiscard]] std::string getTypeName() const override
  {
    return std::string(COMPONENT_TYPE);
  }

  /**
   * @brief Updates the visual representation based on the wire state.
   * @param state The incoming logic state.
   */
  void setState(State state);

  void applyStartValue() override;
  void resetSimulationState() override;

  void paint(QPainter* painter, const QStyleOptionGraphicsItem* option,
             QWidget* widget) override;

private:
  static const QString& getUnknownShapePath()
  {
    static const QString path = ":/other_components/output_unknown.svg";
    return path;
  }
  static const QString& getOnShapePath()
  {
    static const QString path = ":/other_components/output_on.svg";
    return path;
  }
  static const QString& getOffShapePath()
  {
    static const QString path = ":/other_components/output_off.svg";
    return path;
  }

  QRectF boundingRect() const override;
};

/**
 * @class GraphicalBusOutput
 * @brief Represents a multi-bit data bus display output in the UI.
 */
class GraphicalBusOutput : public GraphicalIO {
  Q_OBJECT
public:
  static constexpr std::string_view COMPONENT_TYPE = "BusOutput";

  explicit GraphicalBusOutput(QGraphicsItem* parent = nullptr);

  int type() const override { return SiliconTypes::BUS_OUTPUT; }

  [[nodiscard]] std::string getTypeName() const override
  {
    return std::string(COMPONENT_TYPE);
  }

  void setComponent(const Component_ptr& component) override;

  /**
   * @brief Updates the display shape based on the state of the incoming bus.
   * Handles edge cases like Unknown/high-impedance bits and widths that are too large to
   * display as hex.
   * @param bus The incoming bus.
   */
  void setBusState(const Bus& bus);

  void refreshFromComponent();
  void applyStartValue() override;
  void resetSimulationState() override;

  void paint(QPainter* painter, const QStyleOptionGraphicsItem* option,
             QWidget* widget) override;

private:
  void   installPropertyCallbacks();
  QRectF boundingRect() const override;
};

}  // namespace SILICON::ui
