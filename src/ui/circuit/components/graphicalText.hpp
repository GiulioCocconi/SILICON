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

#include <ui/circuit/diagram/graphicalComponent.hpp>

namespace SILICON::ui {

/** Text annotation supporting *bold*, _italics_, and $LaTeX math$. */
class GraphicalText : public GraphicalComponent {
public:
  static constexpr std::string_view COMPONENT_TYPE = "Text";

  explicit GraphicalText(QGraphicsItem* parent = nullptr);

  [[nodiscard]] int         type() const override { return TEXT; }
  [[nodiscard]] std::string getTypeName() const override
  {
    return std::string(COMPONENT_TYPE);
  }
  [[nodiscard]] const PropertyMap& getProperties() const override { return properties; }
  [[nodiscard]] PropertyDefinitionView propertyDefinitions() const override;
  [[nodiscard]] PropertyPresentation
                     propertyPresentation(std::string_view key) const override;
  [[nodiscard]] bool participatesInCollisions() const override { return false; }

  [[nodiscard]] std::span<const ResizeHandle> resizeHandles() const override
  {
    return AllResizeHandles;
  }
  [[nodiscard]] PropertyMap resizedProperties(QSizeF size, ResizeHandle handle,
                                              const PropertyMap& initial) override;

  void applyProperty(std::string_view key, const PropertyValue& value) override;
  [[nodiscard]] nlohmann::ordered_json serialize() const override;
  void loadSerializedState(const nlohmann::json& json) override;

private:
  void        setProperties(PropertyMap next);
  PropertyMap properties;
};

}  // namespace SILICON::ui
