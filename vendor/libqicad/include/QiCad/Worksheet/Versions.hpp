/// @file
/// Format versions and root records of the worksheet file (`*.kicad_wks`).
#pragma once

#include <cstdint>

namespace qicad::worksheet {

    /// Format versions of the worksheet file.
    namespace versions {
        inline constexpr std::int64_t firstVersioned = 20210606;  ///< `kicad_wks`; percent substitutions before this
        inline constexpr std::int64_t fontFace = 20220228;        ///< Named font faces
        inline constexpr std::int64_t base64Bitmaps = 20230607;   ///< `(data BASE64...)` bitmaps; `pngdata` before this
        inline constexpr std::int64_t current = 20231118;         ///< `generator_version`; the version written
    }  // namespace versions

    /// The root record a worksheet was read from.  Writing always uses KicadWorksheet.
    enum class Root {
        KicadWorksheet,  ///< `kicad_wks`
        DrawingSheet,    ///< `drawing_sheet`: legacy versioned spelling
        PageLayout,      ///< `page_layout`: legacy unversioned worksheet (version 0)
    };

}  // namespace qicad::worksheet
