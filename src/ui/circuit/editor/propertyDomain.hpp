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

#include <algorithm>
#include <core/component.hpp>

namespace SILICON::ui {

// An empty choices list means unrestricted, so distinguish that from an empty
// intersection by returning false. Keep the first declaration's choice order.
inline bool intersectPropertyDomains(core::PropertyConstraints&        bounds,
                                     std::vector<core::PropertyValue>& choices,
                                     const core::PropertyDefinition&   other)
{
  if (other.constraints.minimum)
    bounds.minimum = std::max(bounds.minimum.value_or(*other.constraints.minimum),
                              *other.constraints.minimum);
  if (other.constraints.maximum)
    bounds.maximum = std::min(bounds.maximum.value_or(*other.constraints.maximum),
                              *other.constraints.maximum);
  if (bounds.minimum && bounds.maximum && *bounds.minimum > *bounds.maximum)
    return false;
  const bool constrained = !choices.empty() || !other.acceptedValues.empty();
  if (choices.empty())
    choices = std::vector<core::PropertyValue>(other.acceptedValues);
  else if (!other.acceptedValues.empty())
    std::erase_if(choices, [&](const auto& value) {
      return !std::ranges::contains(other.acceptedValues, value);
    });
  std::erase_if(choices, [&](const auto& value) {
    const auto* number = std::get_if<int>(&value);
    return core::propertyType(value) != other.type
           || (number && !bounds.contains(*number));
  });
  return !constrained || !choices.empty();
}

}  // namespace SILICON::ui
