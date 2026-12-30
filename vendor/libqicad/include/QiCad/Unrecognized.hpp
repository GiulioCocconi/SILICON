/// @file
/// Material of the S-expression formats that this library keeps but does not
/// interpret: comment lines, and forms it does not type (members of a newer
/// format, say).  Both are written back as they were read, so that a
/// read/write cycle loses nothing.
#pragma once

#include <memory>
#include <string>
#include <utility>

namespace qicad {

    namespace detail {
        struct UnrecognizedAccess;
    }  // namespace detail

    /// A whole-line `#` comment.  `text` is everything after the `#`.
    struct Comment {
        std::string text;  ///< The comment's text.

        friend bool operator==(const Comment&, const Comment&) = default;
    };

    /// A form this library does not interpret, kept exactly as it was read.
    /// Only reading creates one, and writing puts it back unchanged.  Whether
    /// strict writing accepts it depends on the format (see each document's
    /// reading and writing notes): boards, footprints and schematics write it
    /// back; custom rules and worksheets refuse it.
    class Unrecognized {
    public:
        /// The keyword the form begins with (the `name` of `(name ...)`), or the
        /// text of a lone value.
        [[nodiscard]] const std::string& name() const noexcept;

        friend bool operator==(const Unrecognized& a, const Unrecognized& b);

    private:
        struct Form;

        explicit Unrecognized(std::shared_ptr<const Form> form) noexcept : _form(std::move(form)) {}

        std::shared_ptr<const Form> _form;

        friend struct detail::UnrecognizedAccess;
    };

}  // namespace qicad
