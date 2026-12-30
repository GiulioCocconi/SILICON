/// @file
/// Internal: binding helpers shared by the S-expression formats (boards and
/// schematics) - value readers, member dispatch, and common forms.
#pragma once

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <functional>
#include <locale>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "Detail/Reader.hpp"
#include "Detail/SExpression.hpp"
#include "Detail/Unrecognized.hpp"
#include "QiCad/Drawing.hpp"

namespace qicad::detail::sx {

    using sexpr::Atom;
    using sexpr::List;
    using sexpr::Node;

    /// State shared while binding one document.
    struct BindContext {
        /// A context that reports to `context`.
        explicit BindContext(ParseContext& context) : pc(context) {}

        ParseContext& pc;
        /// The declared format version of the document.
        std::int64_t version = 0;
    };

    /// @name Locations and descriptions
    /// @{

    /// `path`, with the line and column `p` after it.
    inline std::string where(const std::string& path, sexpr::Position p) {
        if (p.line == 0) {
            return path;
        }
        return path + " (line " + std::to_string(p.line) + ", column " + std::to_string(p.column) + ")";
    }

    /// What `n` is, as an error names it.
    inline std::string describe(const Node& n) {
        if (n.isComment()) {
            return "a comment";
        }
        if (n.isList()) {
            return "a list (" + n.list().head + " ...)";
        }
        if (n.atom().quoted) {
            return "the string \"" + n.atom().value + "\"";
        }
        return "the atom " + n.atom().value;
    }

    /// Index of the first direct child list with this head, if any.
    inline std::optional<std::size_t> childIndex(const List& l, std::string_view head) {
        for (std::size_t i = 0; i < l.args.size(); ++i) {
            if (l.args[i].isList() && l.args[i].list().head == head) {
                return i;
            }
        }
        return std::nullopt;
    }
    /// @}

    /// @name Value readers
    /// @{

    template <typename Float>
    inline std::from_chars_result readDecimal(std::string_view text, Float& value) {
        const auto* const end = text.data() + text.size();
        if constexpr (requires { std::from_chars(text.data(), end, value); }) {
            return std::from_chars(text.data(), end, value);
        } else {
            // Some libc++ targets lack the floating-point overload. The caller has
            // already checked the token's decimal syntax.
            std::istringstream stream{std::string(text)};
            stream.imbue(std::locale::classic());
            stream >> value;
            const bool underflow = value == 0 && text.find_first_of("123456789") < text.find_first_of("eE");
            if (stream.fail() || underflow) {
                return {end, std::errc::result_out_of_range};
            }
            return {end, {}};
        }
    }

    /// `n` as a number; none, and reported, when it is none.
    inline std::optional<double> number(BindContext& c, const Node& n, const std::string& path) {
        if (!n.isAtom() || n.atom().quoted || !sexpr::isNumber(n.atom().value)) {
            c.pc.report(ErrorCode::TypeMismatch, where(path, n.position()), "expected a number, found " + describe(n));
            return std::nullopt;
        }
        std::string_view text = n.atom().value;
        if (text.front() == '+') {
            text.remove_prefix(1);
        }
        double value = 0.0;
        const auto result = readDecimal(text, value);
        if (result.ec == std::errc::result_out_of_range || !std::isfinite(value)) {
            c.pc.report(ErrorCode::OutOfRange, where(path, n.position()), "number " + n.atom().value + " is not representable as a finite value");
            return std::nullopt;
        }
        if (result.ec != std::errc{} || result.ptr != text.data() + text.size()) {
            c.pc.report(ErrorCode::TypeMismatch, where(path, n.position()), "malformed number " + n.atom().value);
            return std::nullopt;
        }
        return value;
    }

    /// `n` as an integer; none, and reported, when it is none.
    inline std::optional<std::int64_t> integer(BindContext& c, const Node& n, const std::string& path) {
        if (!n.isAtom() || n.atom().quoted || !sexpr::is_integer(n.atom().value)) {
            c.pc.report(ErrorCode::TypeMismatch, where(path, n.position()), "expected an integer, found " + describe(n));
            return std::nullopt;
        }
        std::string_view text = n.atom().value;
        if (text.front() == '+') {
            text.remove_prefix(1);
        }
        std::int64_t value = 0;
        const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
        if (result.ec != std::errc{}) {
            c.pc.report(ErrorCode::OutOfRange, where(path, n.position()), "integer " + n.atom().value + " does not fit in 64 bits");
            return std::nullopt;
        }
        return value;
    }

    /// A string-valued field: quoted string or atom.
    inline std::optional<std::string> string(BindContext& c, const Node& n, const std::string& path) {
        if (!n.isAtom()) {
            c.pc.report(ErrorCode::TypeMismatch, where(path, n.position()), "expected a string, found " + describe(n));
            return std::nullopt;
        }
        return n.atom().value;
    }

    /// Check that a value form has between min and max arguments, all atoms.
    inline bool arity(BindContext& c, const List& l, const std::string& path, std::size_t min, std::size_t max) {
        for (const auto& a : l.args) {
            if (!a.isAtom()) {
                c.pc.report(ErrorCode::InvalidValue, where(path, a.position()), "(" + l.head + " ...) may only contain values, found " + describe(a));
                return false;
            }
        }
        if (l.args.size() < min || l.args.size() > max) {
            const std::string expected = min == max ? std::to_string(min) : std::to_string(min) + " to " + std::to_string(max);
            c.pc.report(ErrorCode::InvalidDimensions, where(path, l.position),
                        "(" + l.head + " ...) takes " + expected + " value(s), found " + std::to_string(l.args.size()));
            return false;
        }
        return true;
    }

    /// The one number `l` holds; none, and reported, when it holds anything else.
    inline std::optional<double> singleNumber(BindContext& c, const List& l, const std::string& path) {
        if (!arity(c, l, path, 1, 1)) {
            return std::nullopt;
        }
        return number(c, l.args[0], path);
    }

    /// The one integer `l` holds; none, and reported, when it holds anything else.
    inline std::optional<std::int64_t> singleInteger(BindContext& c, const List& l, const std::string& path) {
        if (!arity(c, l, path, 1, 1)) {
            return std::nullopt;
        }
        return integer(c, l.args[0], path);
    }

    /// The one string `l` holds; none, and reported, when it holds anything else.
    inline std::optional<std::string> singleString(BindContext& c, const List& l, const std::string& path) {
        if (!arity(c, l, path, 1, 1)) {
            return std::nullopt;
        }
        return string(c, l.args[0], path);
    }

    /// The strings `l` holds; none, and reported, when it holds anything else.
    /// `l` as a point, `(HEAD X Y)`; none, and reported, when it is none.
    inline std::optional<Point2d> point(BindContext& c, const List& l, const std::string& path) {
        if (!arity(c, l, path, 2, 2)) {
            return std::nullopt;
        }
        const auto x = number(c, l.args[0], path);
        const auto y = number(c, l.args[1], path);
        if (!x || !y) {
            return std::nullopt;
        }
        return Point2d{*x, *y};
    }

    /// `l` as a colour, `(color R G B A)`; none, and reported, when it is none.
    inline std::optional<Color4f> color(BindContext& c, const List& l, const std::string& path) {
        if (!arity(c, l, path, 4, 4)) {
            return std::nullopt;
        }
        const auto r = integer(c, l.args[0], path);
        const auto g = integer(c, l.args[1], path);
        const auto b = integer(c, l.args[2], path);
        const auto a = number(c, l.args[3], path);
        if (!r || !g || !b || !a) {
            return std::nullopt;
        }
        return Color4f(static_cast<float>(*r), static_cast<float>(*g), static_cast<float>(*b), static_cast<float>(*a));
    }

    using ListHandler = std::function<bool(const List&, const std::string&)>;

    /// Store a `(generator NAME)` or `(generator_version VERSION)` value in
    /// `out`, creating it when the document has named neither yet.
    inline void generatorMember(std::optional<Generator>& out, std::string_view head, std::string value) {
        if (!out) {
            out.emplace();
        }
        (head == "generator" ? out->name : out->version.emplace()) = std::move(value);
    }

    /// Reads the members of a list, each by what was set for its head.
    class Members {
    public:
        /// A reader of the members of `list`, found at `path`.
        Members(BindContext& c, const List& list, std::string path) : _c(c), _list(list), _path(std::move(path)) {}

        Members(const Members&) = delete;
        Members& operator=(const Members&) = delete;

        /// Sets what reads the lists whose head is `head`, which may occur twice only if `repeatable`.
        void on(std::string head, ListHandler handler, bool repeatable = false) {
            _lists.push_back(ListEntry{std::move(head), std::move(handler), repeatable, 0});
        }

        /// A bare keyword atom among the members (legacy flags, via types).
        void onAtom(std::string text, std::function<void()> action) { _atoms.push_back(AtomEntry{std::move(text), std::move(action)}); }

        /// As above, handing each unclaimed (or, leniently, rejected) child to
        /// `unclaimed` in document order.
        void run(std::size_t first, const std::function<void(const Node&)>& unclaimed) {
            for (std::size_t i = first; i < _list.args.size(); ++i) {
                if (_c.pc.failed()) {
                    return;
                }
                const Node& node = _list.args[i];
                if (node.isComment()) {
                    unclaimed(node);
                    continue;
                }
                if (node.isAtom()) {
                    const Atom& a = node.atom();
                    const auto it = std::ranges::find_if(_atoms, [&](const AtomEntry& e) { return !a.quoted && e.text == a.value; });
                    if (it != _atoms.end()) {
                        it->action();
                    } else {
                        unclaimed(node);
                    }
                    continue;
                }
                const List& child = node.list();
                const auto it = std::ranges::find_if(_lists, [&](const ListEntry& e) { return e.head == child.head; });
                if (it == _lists.end()) {
                    unclaimed(node);
                    continue;
                }
                std::string childPath = _path + "/" + child.head;
                if (it->repeatable) {
                    childPath += "[" + std::to_string(it->count) + "]";
                }
                ++it->count;
                if (!it->repeatable && !_repeatAll && it->count > 1) {
                    _c.pc.report(ErrorCode::DuplicateEntry, where(childPath, child.position), "(" + child.head + " ...) may appear only once");
                    unclaimed(node);
                    continue;
                }
                if (!it->handler(child, childPath)) {
                    unclaimed(node);
                }
            }
        }

        /// Accept every member more than once: handlers run in source order, so
        /// for a value the last one wins.
        void allowRepeats() noexcept { _repeatAll = true; }

        /// Whether a child has a handler, so that any problem with it was
        /// reported by that handler (rather than it being unknown).
        [[nodiscard]] bool handles(const Node& node) const {
            if (node.isList()) {
                return std::ranges::any_of(_lists, [&](const ListEntry& e) { return e.head == node.list().head; });
            }
            return node.isAtom() && !node.atom().quoted && std::ranges::any_of(_atoms, [&](const AtomEntry& e) { return e.text == node.atom().value; });
        }

        /// Whether the list can be kept as what it was read as.
        [[nodiscard]] bool valid() const noexcept { return !_c.pc.failed(); }

        /// Where the list is.
        [[nodiscard]] const std::string& path() const noexcept { return _path; }

    private:
        /// What reads the lists with one head.
        struct ListEntry {
            std::string head;
            ListHandler handler;
            bool repeatable;
            std::size_t count;
        };

        /// What to do for an atom.
        struct AtomEntry {
            std::string text;
            std::function<void()> action;
        };

        BindContext& _c;
        const List& _list;
        std::string _path;
        std::vector<ListEntry> _lists;
        std::vector<AtomEntry> _atoms;
        bool _repeatAll = false;
    };
    /// Report a bad positional argument and return false.
    inline bool positional(BindContext& c, const List& l, const std::string& path, std::size_t index, std::string_view what) {
        if (l.args.size() <= index || !l.args[index].isAtom()) {
            const auto position = l.args.size() > index ? l.args[index].position() : l.position;
            c.pc.report(ErrorCode::MissingRequiredField, where(path, position),
                        "(" + l.head + " ...) requires " + std::string(what) + " as argument " + std::to_string(index + 1));
            return false;
        }
        return true;
    }

}  // namespace qicad::detail::sx
