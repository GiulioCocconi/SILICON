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

#include <ui/serialization/gui_component_factory.hpp>
#include <ui/serialization/gui_component_registration.hpp>

namespace SILICON::ui {
using namespace SILICON::core;

GUIComponentFactory::GUIComponentFactory() = default;

GUIComponentFactory GUIComponentFactory::empty()
{
  return GUIComponentFactory{};
}

GUIComponentFactory& GUIComponentFactory::instance()
{
  static GUIComponentFactory factory = [] {
    GUIComponentFactory builtins;
    registerAllGUIComponents(builtins);
    return builtins;
  }();
  return factory;
}

void GUIComponentFactory::registerType(std::string type, Factory factory)
{
  const std::string coreType = type;
  registerType(std::move(type), std::move(factory), {.coreType = coreType});
}

void GUIComponentFactory::registerType(std::string type, Factory factory,
                                       EntryMetadata metadata)
{
  if (!factory)
    throw std::invalid_argument("GUI component registration requires a factory");
  if (metadata.coreType.empty() && !metadata.graphicalMetadata)
    throw std::invalid_argument(
        "GUI component registration requires core or graphical metadata");

  auto [it, inserted] =
      factories.emplace(std::move(type), Entry{std::move(factory), std::move(metadata)});
  if (!inserted) {
    throw std::logic_error(std::string("Duplicate GUI component registration: ")
                           + it->first);
  }
}

std::unique_ptr<GraphicalComponent>
GUIComponentFactory::create(std::string_view type, QGraphicsItem* parent) const
{
  auto it = factories.find(type);
  if (it == factories.end()) {
    throw std::runtime_error(std::string("Unknown GUI component type: ")
                             + std::string{type});
  }
  return it->second.factory(parent);
}

std::unique_ptr<GraphicalComponent>
GUIComponentFactory::createForCoreType(std::string_view coreType,
                                       QGraphicsItem*   parent) const
{
  const Entry*     match = nullptr;
  std::string_view matchedGuiType;

  for (const auto& [guiType, entry] : factories) {
    if (entry.metadata.coreType.empty() || entry.metadata.coreType != coreType)
      continue;

    if (match) {
      throw std::runtime_error(
          std::string("Ambiguous GUI component mapping for core type: ")
          + std::string{coreType} + " (" + std::string{matchedGuiType} + ", " + guiType
          + ")");
    }

    match          = &entry;
    matchedGuiType = guiType;
  }

  if (!match) {
    throw std::runtime_error(std::string("No GUI component registered for core type: ")
                             + std::string{coreType});
  }

  return match->factory(parent);
}

std::vector<std::string> GUIComponentFactory::availableTypes() const
{
  std::vector<std::string> types;
  types.reserve(factories.size());
  for (const auto& [type, _] : factories) {
    types.push_back(type);
  }
  return types;
}

bool GUIComponentFactory::hasType(std::string_view type) const
{
  return factories.contains(type);
}

const GUIComponentFactory::EntryMetadata&
GUIComponentFactory::metadata(std::string_view type) const
{
  auto it = factories.find(type);
  if (it == factories.end()) {
    throw std::runtime_error(std::string("Unknown GUI component type: ")
                             + std::string{type});
  }
  return it->second.metadata;
}

}  // namespace SILICON::ui
