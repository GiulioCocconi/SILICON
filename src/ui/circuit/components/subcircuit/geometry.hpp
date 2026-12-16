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
#include <cstddef>

#include <ui/circuit/diagram/grid.hpp>
#include <ui/circuit/diagram/portGeometry.hpp>

namespace SILICON::ui {
inline constexpr int EXTERNAL_PORT_MARGIN_GRID  = 2;
inline constexpr int EXTERNAL_PORT_SPACING_GRID = 2;

/** Places one port in the automatic layout for the entire component shape. */
[[nodiscard]] inline QPoint automaticPortPosition(const QSize& size, bool input,
                                                  std::size_t index, std::size_t count)
{
  const int margin       = gridToPixels(EXTERNAL_PORT_MARGIN_GRID);
  const int spacing      = gridToPixels(EXTERNAL_PORT_SPACING_GRID);
  const int columnHeight = (static_cast<int>(count) - 1) * spacing;
  const int firstPortY   = size.height() / 2 - columnHeight / 2;
  return {input ? -margin : size.width() + margin,
          firstPortY + static_cast<int>(index) * spacing};
}

/** Places distinct, grid-aligned ports even when the SVG is shorter than the column. */
[[nodiscard]] inline QPoint automaticSvgPortPosition(const QSize& size, bool input,
                                                     std::size_t index, std::size_t count)
{
  const auto point     = automaticPortPosition(size, input, index, count);
  const int  y         = gridToPixels(pixelsToNearestGrid(point.y()));
  const int  overflow  = std::max({0, -y, y - size.height()});
  const int  extension = gridToPixels(EXTERNAL_PORT_MARGIN_GRID) + overflow;
  const int  x         = input ? -extension : size.width() + extension;
  return {gridToPixels(pixelsToNearestGrid(x)), y};
}

[[nodiscard]] inline QRect shapeRect(const QSize& size)
{
  return {QPoint(0, 0), size};
}

/** Constrains a port to a grid-aligned, two-grid-unit extension from the rectangle. */
[[nodiscard]] inline QPoint sanitizePortPosition(const QPointF& position,
                                                 const QRect&   rect)
{
  const auto [side, projection] =
      nearestPortSide(gridToPixels(pixelsToNearestGrid(position)), rect);
  const int extension      = gridToPixels(EXTERNAL_PORT_MARGIN_GRID);
  QPoint    positionOnSide = projection;
  switch (side) {
    case PortSide::LEFT: positionOnSide.rx() -= extension; break;
    case PortSide::RIGHT: positionOnSide.rx() += extension; break;
    case PortSide::UP: positionOnSide.ry() -= extension; break;
    case PortSide::DOWN: positionOnSide.ry() += extension; break;
  }
  return gridToPixels(pixelsToNearestGrid(positionOnSide));
}
}  // namespace SILICON::ui
