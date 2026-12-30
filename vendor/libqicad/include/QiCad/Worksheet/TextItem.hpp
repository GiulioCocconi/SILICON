/// @file
/// Worksheet text.  The conventions of Worksheet.hpp apply.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "QiCad/Drawing.hpp"
#include "QiCad/Worksheet/Coordinate.hpp"
#include "QiCad/Worksheet/ItemBase.hpp"
#include "QiCad/Worksheet/Setup.hpp"

namespace qicad::worksheet {

    /// `(tbtext TEXT ...)`.  Text holds `${VARIABLE}` references (ISSUE_DATE,
    /// REVISION, TITLE, COMMENT1..COMMENT9, #, ##, ...) which the consuming
    /// document expands; they are kept as written.
    ///
    /// `placement` is `(pos X Y [ANCHOR])`, measured from the page corner
    /// `anchor` names (see Coordinate), and `(rotate ANGLE)`, anticlockwise on the
    /// displayed page, written when not zero.  An omitted position is (0 0
    /// rbcorner).
    ///
    /// `text` holds:
    ///  * the font, `(font ...)`, whose absent members fall back to the setup:
    ///    `(face TEXT)`; `(size WIDTH HEIGHT)` as width and height (strict
    ///    writing requires both or neither; lenient writing takes a missing one
    ///    from the setup text size); `(linewidth W)` as thickness;
    ///    the bare `bold` and `italic` flags, read as true and written when
    ///    true; and `(color R G B A)`: 0..255 and opacity 0..1.  A worksheet
    ///    font has no line spacing.  No `font` list is written when nothing in
    ///    it is set.
    ///  * the justification, `(justify ...)`: absent means left and vertically
    ///    centred.  Reading stores it only when it differs from that; it is
    ///    never mirrored.
    /// Worksheet text cannot be hidden or carry a hyperlink.  Strict writing
    /// refuses a hidden or linked text, a mirrored justification and a line
    /// spacing; lenient writing drops them.
    struct TextItem : ItemBase {
        qicad::Text text;                     ///< The text and its effects.
        geo::RigidTransform placement;        ///< Where it is from its anchor, and how it is turned.
        Anchor anchor = Anchor::RightBottom;  ///< The corner its position is measured from.
        /// `(maxlen D)`, `(maxheight D)`: nonzero limits the text is shrunk to fit.
        std::optional<double> maxLength;
        std::optional<double> maxHeight;  ///< The height the text is shrunk to fit; absent or 0 for no limit.
        /// `(incrlabel N)`: added to the final number or letter of each repeat;
        /// absent means 1.
        std::optional<std::int64_t> incrementLabel;

        friend bool operator==(const TextItem&, const TextItem&) = default;
    };

    /// Text from before 20210606 converted to the current notation.  First the
    /// paired-tilde overbars: `~` toggles an overbar and `~~` is a literal tilde;
    /// an open overbar ends before a space, `}` or `)`, or at the end, and is
    /// written `~{TEXT}`.  Text that is exactly `~`, or already contains `~{`, is
    /// left alone.  Then the percent substitutions become `${VARIABLE}`
    /// references: %D ISSUE_DATE, %R REVISION, %K KICAD_VERSION, %Z PAPER, %S #,
    /// %N ##, %F FILENAME, %L LAYER, %P SHEETPATH, %Y COMPANY, %T TITLE,
    /// %C0..%C8 COMMENT1..COMMENT9, and %% a percent sign.  Any other percent
    /// sequence is consumed: `%` with the character after it (`%C` with the
    /// character after that too, so `%C9` and `%Cx` are dropped), or a final lone
    /// `%`.
    [[nodiscard]] std::string convertLegacyText(std::string_view text);

}  // namespace qicad::worksheet
