/// @file
/// Generic, lossless S-expression document model used by the KiCad board
/// format (and suitable for other S-expression KiCad files).
///
/// Lexical rules (from the format specification):
///  * A list is `(`, a head atom, zero or more atoms or lists, `)`.
///  * A quoted string is delimited by `"`, may not contain a raw line break,
///    and supports the escapes `\"`, `\\`, `\a`, `\b`, `\f`, `\n`, `\r`, `\t` and `\v`,
///    one to three octal digits, and `\x` followed by one or two hexadecimal digits.
///  * An atom is a non-empty run of bytes other than space, tab, CR, LF, `(`
///    and `)` (and, from board format 20240706, `|`; that rule is applied by
///    the board reader, which knows the declared version).
///  * A line whose first non-white character is `#` is a comment.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "QiCad/Common.hpp"

namespace qicad::sexpr {

    /// 1-based source position; line 0 means "not read from text".
    struct Position {
        std::size_t line = 0;
        std::size_t column = 0;
    };

    /// An atom or quoted string.  `value` is the decoded text.  Whether it was
    /// quoted is kept so that untouched data is written back the same way.
    struct Atom {
        std::string value;
        bool quoted = false;
        Position position{};

        /// An atom with no quotes.
        [[nodiscard]] static Atom symbol(std::string text) { return Atom{std::move(text), false, {}}; }

        /// An atom in quotes.
        [[nodiscard]] static Atom string(std::string text) { return Atom{std::move(text), true, {}}; }

        friend bool operator==(const Atom& a, const Atom& b) { return a.value == b.value && a.quoted == b.quoted; }
    };

    /// A whole-line `#` comment.  `text` is everything after the `#`.
    struct Comment {
        std::string text;
        Position position{};

        friend bool operator==(const Comment& a, const Comment& b) { return a.text == b.text; }
    };

    struct Node;

    /// A list: its head atom and its arguments (atoms, lists and comments).
    struct List {
        std::string head;
        std::vector<Node> args;
        Position position{};

        List() = default;
        /// A list whose head is `_head`, with nothing after it.
        explicit List(std::string _head);

        /// @name Builders for writing
        ///
        /// Builders for writing.
        /// @{

        /// Appends `node`.
        List& add(Node node);
        /// Appends an atom with no quotes.
        List& symbol(std::string text);
        /// Appends an atom in quotes.
        List& string(std::string text);
        /// Appends a number.
        List& number(double value);
        /// Appends an integer.
        List& integer(std::int64_t value);

        friend bool operator==(const List& a, const List& b);
        /// @}
    };

    /// A node of an S-expression: an atom, a list or a comment.
    struct Node {
        std::variant<Atom, List, Comment> value;

        Node() = default;

        /// A node that is `atom`.
        Node(Atom atom) : value(std::move(atom)) {}  // NOLINT(google-explicit-constructor)

        /// A node that is `list`.
        Node(List list) : value(std::move(list)) {}  // NOLINT(google-explicit-constructor)

        /// A node that is `comment`.
        Node(Comment comment) : value(std::move(comment)) {}  // NOLINT(google-explicit-constructor)

        /// Whether it is an atom.
        [[nodiscard]] bool isAtom() const noexcept { return std::holds_alternative<Atom>(value); }

        /// Whether it is a list.
        [[nodiscard]] bool isList() const noexcept { return std::holds_alternative<List>(value); }

        /// Whether it is a comment.
        [[nodiscard]] bool isComment() const noexcept { return std::holds_alternative<Comment>(value); }

        /// The atom it is.  It must be one.
        [[nodiscard]] const Atom& atom() const { return std::get<Atom>(value); }

        /// The list it is.  It must be one.
        [[nodiscard]] const List& list() const { return std::get<List>(value); }

        /// The comment it is.  It must be one.
        [[nodiscard]] const Comment& comment() const { return std::get<Comment>(value); }

        /// Where in the text it starts.
        [[nodiscard]] Position position() const;

        friend bool operator==(const Node&, const Node&) = default;
    };

    // Defined here, where Node is complete.
    inline List::List(std::string _head) : head(std::move(_head)) {}

    inline bool operator==(const List& a, const List& b) {
        return a.head == b.head && a.args == b.args;
    }

    /// Lexical variations; the defaults are the board and schematic rules.  The
    /// custom design-rules format sets all of them.
    struct ParseOptions {
        /// A backslash that does not begin one of the listed escapes (including
        /// `\x` without a hexadecimal digit) is kept as data, and the character
        /// after it is read normally.  Otherwise such a sequence is an error.
        bool keepUnknownEscapes = false;
        /// An octal escape above \377 keeps its low eight bits.  Otherwise it is
        /// an error.
        bool wrapOctalEscapes = false;
        /// A list may begin with `(`, `)` or a quoted string instead of a head
        /// atom; it is read with an empty `head`.  Otherwise that is an error.
        bool allowHeadlessLists = false;
    };

    /// Parse a whole document: the top-level nodes (lists and comments).
    /// Syntax errors are reported with ErrorCode::InvalidSyntax or
    /// ErrorCode::InvalidEncoding and a "line L, column C" location.
    [[nodiscard]] Result<std::vector<Node>> parse(std::string_view text);
    [[nodiscard]] Result<std::vector<Node>> parse(std::string_view text, const ParseOptions& options);

    /// True if `text` is a number per the format grammar: optional sign, digits
    /// with an optional decimal point (at least one digit overall), optional
    /// exponent.
    [[nodiscard]] bool isNumber(std::string_view text) noexcept;
    /// True if `text` is an integer: optional sign and one or more digits.
    [[nodiscard]] bool is_integer(std::string_view text) noexcept;
    /// Shortest decimal (never exponent) form that reads back as `value`.
    [[nodiscard]] std::string formatNumber(double value);
    /// As for double, with the shortest digits that identify the float.
    [[nodiscard]] std::string formatNumber(float value);

}  // namespace qicad::sexpr
