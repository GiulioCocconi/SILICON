/// @file
/// The items of a worksheet.  The conventions of Worksheet.hpp apply.
#pragma once

#include <variant>

#include "QiCad/Unrecognized.hpp"
#include "QiCad/Worksheet/GeometryItem.hpp"
#include "QiCad/Worksheet/TextItem.hpp"

namespace qicad::worksheet {

    using Item = std::variant<GeometryItem, TextItem, Unrecognized>;

}  // namespace qicad::worksheet
