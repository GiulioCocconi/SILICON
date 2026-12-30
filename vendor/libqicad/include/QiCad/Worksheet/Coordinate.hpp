/// @file
/// Worksheet coordinates and the page corners they are measured from.  The
/// conventions of Worksheet.hpp apply.
#pragma once

#include <string_view>

namespace qicad::worksheet {

    /// The page-margin corner a coordinate is measured from.
    enum class Anchor {
        RightBottom,  ///< `rbcorner`, the default
        RightTop,     ///< `rtcorner`
        LeftBottom,   ///< `lbcorner`
        LeftTop,      ///< `ltcorner`
    };

    /// The keyword a file spells it with.
    [[nodiscard]] std::string_view to_string(Anchor anchor) noexcept;

    /// `(start|end|pos X Y [ANCHOR])`: a distance from the anchor corner of the
    /// usable page rectangle toward the opposite corner.  The default anchor is
    /// not written.  A coordinate an item omits is (0 0 rbcorner).
    struct Coordinate {
        double x = 0.0;                       ///< How far it is from the corner, across.
        double y = 0.0;                       ///< How far it is from the corner, up or down.
        Anchor anchor = Anchor::RightBottom;  ///< The corner it is measured from.

        friend bool operator==(const Coordinate&, const Coordinate&) = default;
    };

}  // namespace qicad::worksheet
