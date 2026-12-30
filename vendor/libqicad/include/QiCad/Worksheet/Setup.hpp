/// @file
/// Worksheet setup: defaults and page margins.  The conventions of Worksheet.hpp
/// apply.
#pragma once

#include <cstdint>

#include "QiCad/Drawing.hpp"
#include "QiCad/Worksheet/Coordinate.hpp"

namespace qicad::worksheet {

    /// `(setup ...)`: defaults and page margins.  Members missing from a file
    /// take these defaults; all seven are always written, in one setup record.
    struct Setup {
        Vector2d textSize{1.5, 1.5};  ///< `(textsize WIDTH HEIGHT)`
        double lineWidth = 0.0;       ///< `(linewidth W)`: lines and rectangles
        double textLineWidth = 0.0;   ///< `(textlinewidth W)`: text strokes
        double leftMargin = 10.0;     ///< The page's left margin, in mm.
        double rightMargin = 10.0;    ///< The page's right margin, in mm.
        double topMargin = 10.0;      ///< The page's top margin, in mm.
        double bottomMargin = 10.0;   ///< The page's bottom margin, in mm.
        Extra extra;                  ///< What else it holds: comments, and members this library does not type.

        friend bool operator==(const Setup&, const Setup&) = default;
    };

    /// Where a coordinate lies on a page of the given physical size, for the
    /// repeated copy `copy` (0 is the stored position): copy i is first moved by
    /// i times (incrementX, incrementY), then resolved against the usable
    /// rectangle the setup margins leave.
    [[nodiscard]] Point2d resolveCoordinate(const Coordinate& coordinate, const Setup& setup, const Vector2d& page, std::int64_t copy = 0,
                                            double incrementX = 0.0, double incrementY = 0.0);

}  // namespace qicad::worksheet
