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

#include <core/component.hpp>
#include <core/serialization/component_registry.hpp>
#include <ui/serialization/gui_component_factory.hpp>

#include <QSize>

#include <filesystem>
#include <string>
#include <vector>

class QApplication;

namespace SILICON::docs {

/** An additional preview, configured from a fresh editor-default component. */
struct Configuration : core::DocumentationConfiguration {
  QSize previewSize{};
  core::PropertyMap                  effectiveProperties{};
  std::vector<core::PortDescription> ports{};
  std::vector<std::string>           portLabels{};
};

struct Reference {
  std::string                           type{};
  std::string                           guiType{};
  core::ComponentMetadata               metadata{};
  std::vector<core::PropertyDefinition> properties{};
  std::vector<core::PortDescription>    ports{};
  std::vector<std::string>              portLabels{};
  QSize                                 previewSize{};
  std::vector<Configuration>            configurations{};
  core::PropertyMap                     defaultProperties{};
};

std::string            categorySlug(core::ComponentCategory category);
std::string            typeSlug(std::string_view type);
std::string            componentPage(const Reference& reference);
std::vector<Reference> collectReferences(const core::ComponentRegistry& registry,
                                         const ui::GUIComponentFactory& factory);
void                   generateReference(const std::filesystem::path&   output,
                                         const core::ComponentRegistry& registry,
                                         const ui::GUIComponentFactory& factory, QApplication& app);

}  // namespace SILICON::docs
