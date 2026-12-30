/// Data-only drawing types used by the worksheet model.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "QiCad/Unrecognized.hpp"
#include "QiCad/Worksheet/GeometryTypes.hpp"

namespace qicad {

    /// A child of a typed form that this library does not interpret: a comment
    /// or an unrecognized form.
    using ExtraItem = std::variant<Comment, Unrecognized>;

    /// Children of a typed form that this library does not interpret (and
    /// comments), kept in their original relative order.
    using Extra = std::vector<ExtraItem>;

    /// How text is set: `(font ...)`.
    struct Font {
        std::optional<double> height;       ///< `size` first value
        std::optional<double> width;        ///< `size` second value
        std::optional<std::string> face;    ///< The name of an outline font; none for the stroke font.
        std::optional<double> lineSpacing;  ///< The distance between lines, as a multiple of the font's own.
        std::optional<double> thickness;    ///< How thick the strokes are.
        std::optional<bool> bold;           ///< Whether it is bold.
        std::optional<bool> italic;         ///< Whether it is italic.
        std::optional<Color4f> color;       ///< Its colour.
        Extra extra;                        ///< What else it holds: comments, and members this library does not type.

        friend bool operator==(const Font&, const Font&) = default;
    };

    /// Where text is, across, from its position.
    enum class HorizontalJustification {
        Center,  ///< Centred on its position.
        Left,    ///< From its position, rightward.
        Right    ///< Up to its position.
    };
    /// Where text is, up and down, from its position.
    enum class VerticalJustification {
        Center,  ///< Centred on its position.
        Top,     ///< Below its position.
        Bottom   ///< Above its position.
    };

    /// `(justify ...)`: an omitted axis is centered.
    struct Justification {
        HorizontalJustification horizontal = HorizontalJustification::Center;  ///< Where it is, across.
        VerticalJustification vertical = VerticalJustification::Center;        ///< Where it is, up and down.
        bool mirror = false;                                                   ///< Whether it is mirrored.

        friend bool operator==(const Justification&, const Justification&) = default;
    };

    struct Text {
        std::string text;                            ///< The text itself, its text variables and markup as written.
        Font font;                                   ///< How it is set.
        std::optional<Justification> justification;  ///< Where it is from its position, and whether it is mirrored.

        friend bool operator==(const Text&, const Text&) = default;
    };

    /// A segment drawn with a line width.
    struct Line {
        geo::Line2d line;                 ///< The segment's ends.
        std::optional<double> lineWidth;  ///< How wide it is drawn.

        friend bool operator==(const Line&, const Line&) = default;
    };

    /// An axis-aligned rectangle drawn with a line width.
    struct Rectangle {
        geo::Box2d box;                   ///< Its corners.
        std::optional<double> lineWidth;  ///< How wide its outline is drawn.

        friend bool operator==(const Rectangle&, const Rectangle&) = default;
    };

    /// Filled contours with an optional outline.  Each contour's points are
    /// relative to the placement's position, rotated about it by its angle.
    struct Polygon {
        std::optional<geo::RigidTransform> placement;  ///< Where its contours are placed.
        /// The outline width.
        std::optional<double> lineWidth;
        std::vector<geo::Polygon2d> contours;  ///< Its contours, each closed.

        friend bool operator==(const Polygon&, const Polygon&) = default;
    };

    /// An embedded image.  `data` holds the encoded image bytes, whichever
    /// encoding they use (a PNG, or a JPEG).
    struct Bitmap {
        std::optional<Vector2d> position;  ///< Where its centre is.
        std::optional<double> scale;       ///< How much it is scaled.
        std::vector<std::uint8_t> data;    ///< The image file's bytes.

        friend bool operator==(const Bitmap&, const Bitmap&) = default;
    };

}  // namespace qicad
