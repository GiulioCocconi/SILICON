/// Read-only worksheet content and parsing, extracted from libqicad.
#pragma once

#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

#include "QiCad/Common.hpp"
#include "QiCad/Worksheet/Item.hpp"
#include "QiCad/Worksheet/Setup.hpp"
#include "QiCad/Worksheet/Versions.hpp"

namespace qicad {

    namespace worksheet {

        /// The content of a Worksheet: a plain value, which readers fill and other
        /// documents embed.
        struct Content {
            /// The root it was read from (always written as `kicad_wks`).
            worksheet::Root root = worksheet::Root::KicadWorksheet;
            /// The declared version (0 for `page_layout`); always written as
            /// worksheet::versions::current.
            std::int64_t version = worksheet::versions::current;
            /// The producer recorded in the file read.  A writer must identify
            /// itself, so Generator::currentLibQiCad is always written.
            std::optional<Generator> generator;
            worksheet::Setup setup;              ///< The defaults and the page's margins.
            std::vector<worksheet::Item> items;  ///< What is drawn on the page, in file order.

            friend bool operator==(const Content&, const Content&) = default;
        };

    }  // namespace worksheet

    [[nodiscard]] Result<worksheet::Content> parseWorksheet(std::string_view text);
    [[nodiscard]] Result<ReadResult<worksheet::Content>> parseWorksheet(std::string_view text, Validation validation);

}  // namespace qicad
