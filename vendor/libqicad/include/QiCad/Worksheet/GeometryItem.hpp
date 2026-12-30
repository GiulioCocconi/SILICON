/// @file
/// Worksheet lines, rectangles, polygons and bitmaps.  The conventions of
/// Worksheet.hpp apply.
#pragma once

#include <variant>

#include "QiCad/Drawing.hpp"
#include "QiCad/Worksheet/Coordinate.hpp"
#include "QiCad/Worksheet/ItemBase.hpp"
#include "QiCad/Worksheet/Setup.hpp"

namespace qicad::worksheet {

    /// The geometry a GeometryItem draws.
    using Geometry = std::variant<Line, Rectangle, Polygon, Bitmap>;

    /// `(line ...)`, `(rect ...)`, `(polygon ...)` or `(bitmap ...)`, according
    /// to the geometry it holds.  The geometry's positions are coordinates
    /// measured from the page corners `anchor` and `endAnchor` name (see
    /// Coordinate); an omitted position means (0 0 rbcorner).
    ///
    ///  * `line` and `rect`: the line's or box's start and end, which an
    ///    omitted one leaves at (0 0) and are always written.  The line width,
    ///    when absent, is the setup line width.
    ///  * `polygon`: `(pos ...)` and `(rotate ...)` are the placement, and each
    ///    contour is one `pts` record.  A rotation read without a position is
    ///    placed at (0 0).  The line width, when absent, is 0 (no setup
    ///    default).  Strict writing requires the position and at least one
    ///    contour.
    ///  * `bitmap`: the data is written unchanged, never transcoded, as quoted
    ///    base64 `(data ...)` chunks; JPEG data is decoded only when built with
    ///    libjpeg.  Writing refuses, in both modes, a bitmap whose data is empty
    ///    or does not decode completely; strict writing also requires the
    ///    position and scale.  An omitted scale means 1.  A bitmap `linewidth`
    ///    is historical input with no effect: it is accepted and dropped.
    struct GeometryItem : ItemBase {
        Geometry geometry;  ///< What is drawn, its positions measured from `anchor` and `endAnchor`.
        /// The anchor of a line's or rectangle's start, or of a polygon's or
        /// bitmap's position.
        Anchor anchor = Anchor::RightBottom;
        /// The anchor of a line's or rectangle's end; unused by the others.
        Anchor endAnchor = Anchor::RightBottom;

        friend bool operator==(const GeometryItem&, const GeometryItem&) = default;
    };

}  // namespace qicad::worksheet
