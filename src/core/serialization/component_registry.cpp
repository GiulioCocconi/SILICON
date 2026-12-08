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

#include <core/component.hpp>
#include <core/serialization/component_registry.hpp>

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace SILICON::core {

ComponentRegistry::ComponentRegistry() = default;

ComponentRegistry ComponentRegistry::empty()
{
  return ComponentRegistry{};
}

ComponentRegistry& ComponentRegistry::instance()
{
  static ComponentRegistry registry;
  return registry;
}

namespace {

  bool isValidMetadata(const ComponentMetadata& metadata)
  {
    return !metadata.displayName.empty() && !metadata.description.empty();
  }

}  // namespace

void ComponentRegistry::registerType(std::string type, Factory factory)
{
  if (!factory)
    throw std::invalid_argument("Component registration requires a factory");

  const ComponentMetadata metadata = factory()->metadata();
  if (!isValidMetadata(metadata))
    throw std::invalid_argument("Component registration requires metadata");

  auto [it, inserted] = types.emplace(std::move(type), Entry{std::move(factory)});
  if (!inserted) {
    throw std::logic_error(std::string("Duplicate component registration: ") + it->first);
  }
}

Component_ptr ComponentRegistry::create(std::string_view type) const
{
  auto it = types.find(type);
  if (it == types.end()) {
    throw std::runtime_error(std::string("Unknown component type: ") + std::string{type});
  }
  return it->second.factory();
}

bool ComponentRegistry::hasType(std::string_view type) const
{
  return types.contains(type);
}

ComponentTypeDescription ComponentRegistry::describeType(std::string_view type) const
{
  const auto component = create(type);
  return {.metadata   = component->metadata(),
          .properties = component->declaredProperties() | std::ranges::to<std::vector>()};
}

ComponentDescription
ComponentRegistry::describeConfiguration(std::string_view   type,
                                         const PropertyMap& configuration) const
{
  const auto component = create(type);
  component->setProperties(configuration);
  return component->describe();
}

ComponentMetadata ComponentRegistry::metadata(std::string_view type) const
{
  auto it = types.find(type);
  if (it == types.end()) {
    throw std::runtime_error(std::string("Unknown component type: ") + std::string{type});
  }
  return it->second.factory()->metadata();
}

std::vector<std::string> ComponentRegistry::availableTypes() const
{
  return types | std::views::keys | std::ranges::to<std::vector>();
}

std::string_view componentCategoryName(const ComponentCategory category)
{
  using Category = ComponentCategory;
  switch (category) {
    case Category::Gates: return "Gates";
    case Category::Multiplexers: return "Multiplexers";
    case Category::Arithmetic: return "Arithmetic";
    case Category::FlipFlops: return "Flip Flops";
    case Category::Register: return "Register";
    case Category::Memory: return "Memory";
    case Category::Subcircuits: return "Subcircuits";
    case Category::Inputs: return "Inputs";
    case Category::Outputs: return "Outputs";
    case Category::Utils: return "Utils";
  }
  std::unreachable();
}

}  // namespace SILICON::core
