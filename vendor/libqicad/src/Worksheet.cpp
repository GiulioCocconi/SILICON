/// The worksheet binder and coordinate helpers extracted from libqicad.
#include "QiCad/Worksheet.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <system_error>
#include <utility>

#include "Detail/SExpression.hpp"
#include "Detail/SExpressionBind.hpp"
#include "Detail/Unrecognized.hpp"

namespace qicad::detail {

    std::optional<std::vector<unsigned char>> decodeBase64(std::string_view text) {
        static constexpr std::array<std::int8_t, 256> values = [] {
            std::array<std::int8_t, 256> v{};
            v.fill(-1);
            constexpr std::string_view alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
            for (std::size_t i = 0; i < alphabet.size(); ++i) {
                v[static_cast<unsigned char>(alphabet[i])] = static_cast<std::int8_t>(i);
            }
            return v;
        }();
        if (text.size() % 4 != 0) {
            return std::nullopt;
        }
        std::vector<unsigned char> out;
        out.reserve(text.size() / 4 * 3);
        for (std::size_t i = 0; i < text.size(); i += 4) {
            const bool last = i + 4 == text.size();
            std::uint32_t group = 0;
            int padding = 0;
            for (std::size_t j = 0; j < 4; ++j) {
                const char ch = text[i + j];
                if (ch == '=' && last && j >= 2 && (j == 3 || text[i + 3] == '=')) {
                    ++padding;
                    group <<= 6;
                    continue;
                }
                const std::int8_t v = values[static_cast<unsigned char>(ch)];
                if (v < 0 || padding > 0) {
                    return std::nullopt;
                }
                group = (group << 6) | static_cast<std::uint32_t>(v);
            }
            out.push_back(static_cast<unsigned char>(group >> 16));
            if (padding < 2) {
                out.push_back(static_cast<unsigned char>(group >> 8));
            }
            if (padding < 1) {
                out.push_back(static_cast<unsigned char>(group));
            }
        }
        return out;
    }

}  // namespace qicad::detail

namespace qicad {

    namespace {

        using detail::keep;
        using detail::unrecognized;

        namespace sx = detail::sx;
        using sexpr::List;
        using sexpr::Node;
        using sx::describe;
        using sx::Members;
        using sx::where;

        constexpr std::array<std::pair<std::string_view, worksheet::Anchor>, 4> anchors = {{
            {"rbcorner", worksheet::Anchor::RightBottom},
            {"rtcorner", worksheet::Anchor::RightTop},
            {"lbcorner", worksheet::Anchor::LeftBottom},
            {"ltcorner", worksheet::Anchor::LeftTop},
        }};

        constexpr std::array<std::pair<std::string_view, worksheet::Pages>, 2> pageOptions = {{
            {"page1only", worksheet::Pages::FirstOnly},
            {"notonpage1", worksheet::Pages::AllButFirst},
        }};

        /// The justification of text without a `(justify ...)` record.
        constexpr Justification defaultJustification{HorizontalJustification::Left, VerticalJustification::Center};

        template <class E, std::size_t N>
        std::string_view spellingOf(const std::array<std::pair<std::string_view, E>, N>& table, E value) {
            for (const auto& [name, v] : table) {
                if (v == value) {
                    return name;
                }
            }
            return {};
        }

    }  // namespace

    std::string_view worksheet::to_string(worksheet::Anchor anchor) noexcept {
        return spellingOf(anchors, anchor);
    }

    std::string_view worksheet::to_string(worksheet::Pages pages) noexcept {
        return spellingOf(pageOptions, pages);
    }

    Point2d worksheet::resolveCoordinate(const worksheet::Coordinate& coordinate, const worksheet::Setup& setup, const Vector2d& page, std::int64_t copy,
                                         double incrementX, double incrementY) {
        const double x = coordinate.x + static_cast<double>(copy) * incrementX;
        const double y = coordinate.y + static_cast<double>(copy) * incrementY;
        const double left = setup.leftMargin;
        const double top = setup.topMargin;
        const double right = page.x() - setup.rightMargin;
        const double bottom = page.y() - setup.bottomMargin;
        switch (coordinate.anchor) {
            case worksheet::Anchor::LeftTop:
                return {left + x, top + y};
            case worksheet::Anchor::RightTop:
                return {right - x, top + y};
            case worksheet::Anchor::LeftBottom:
                return {left + x, bottom - y};
            case worksheet::Anchor::RightBottom:
                break;
        }
        return {right - x, bottom - y};
    }

    namespace {

        /// The paired-tilde overbar notation converted to `~{TEXT}`.
        std::string convertOverbars(std::string_view text) {
            if (text == "~" || text.find("~{") != std::string_view::npos) {
                return std::string(text);
            }
            std::string out;
            out.reserve(text.size() + 4);
            bool open = false;
            for (std::size_t i = 0; i < text.size(); ++i) {
                const char ch = text[i];
                if (ch == '~') {
                    if (i + 1 < text.size() && text[i + 1] == '~') {
                        out.push_back('~');
                        ++i;
                    } else {
                        out += open ? "}" : "~{";
                        open = !open;
                    }
                    continue;
                }
                if (open && (ch == ' ' || ch == '}' || ch == ')')) {
                    out.push_back('}');
                    open = false;
                }
                out.push_back(ch);
            }
            if (open) {
                out.push_back('}');
            }
            return out;
        }

        /// The percent substitutions converted to `${VARIABLE}` references; other
        /// percent sequences are consumed.
        std::string convertPercents(std::string_view text) {
            std::string out;
            out.reserve(text.size());
            for (std::size_t i = 0; i < text.size(); ++i) {
                if (text[i] != '%') {
                    out.push_back(text[i]);
                    continue;
                }
                if (i + 1 == text.size()) {
                    break;  // a final lone percent sign
                }
                const char key = text[++i];
                if (key == '%') {
                    out.push_back('%');
                    continue;
                }
                if (key == 'C') {
                    // Consumes the character after it; only 0..8 name a comment.
                    if (i + 1 < text.size()) {
                        const char digit = text[++i];
                        if (digit >= '0' && digit <= '8') {
                            out += "${COMMENT";
                            out.push_back(static_cast<char>(digit + 1));
                            out += "}";
                        }
                    }
                    continue;
                }
                std::string_view name;
                switch (key) {
                    case 'D':
                        name = "ISSUE_DATE";
                        break;
                    case 'R':
                        name = "REVISION";
                        break;
                    case 'K':
                        name = "KICAD_VERSION";
                        break;
                    case 'Z':
                        name = "PAPER";
                        break;
                    case 'S':
                        name = "#";
                        break;
                    case 'N':
                        name = "##";
                        break;
                    case 'F':
                        name = "FILENAME";
                        break;
                    case 'L':
                        name = "LAYER";
                        break;
                    case 'P':
                        name = "SHEETPATH";
                        break;
                    case 'Y':
                        name = "COMPANY";
                        break;
                    case 'T':
                        name = "TITLE";
                        break;
                    default:
                        break;
                }
                if (!name.empty()) {
                    out += "${";
                    out += name;
                    out += "}";
                }
            }
            return out;
        }

    }  // namespace

    std::string worksheet::convertLegacyText(std::string_view text) {
        return convertPercents(convertOverbars(text));
    }

    // --- binding ---------------------------------------------------------------------

    namespace {

        /// A copy of a list without comments, at any depth: comments are not
        /// worksheet data.
        List withoutComments(const List& list) {
            List out(list.head);
            out.position = list.position;
            for (const auto& arg : list.args) {
                if (arg.isComment()) {
                    continue;
                }
                out.args.push_back(arg.isList() ? Node(withoutComments(arg.list())) : arg);
            }
            return out;
        }

        /// Makes a worksheet of S-expressions.
        class Binder {
        public:
            explicit Binder(detail::ParseContext& pc) : _pc(pc), _c(pc) {}

            Result<worksheet::Content> document(const std::vector<Node>& nodes) {
                const List* found = nullptr;
                for (const auto& node : nodes) {
                    if (node.isComment()) {
                        continue;
                    }
                    if (node.isAtom()) {
                        return std::unexpected(Error{
                            ErrorCode::InvalidSyntax, where("(document)", node.position()) + ": unexpected " + describe(node) + " outside the root list"});
                    }
                    if (found) {
                        return std::unexpected(
                            Error{ErrorCode::InvalidSyntax, where("(document)", node.position()) + ": the document has more than one root list"});
                    }
                    found = &node.list();
                }
                if (!found) {
                    return std::unexpected(Error{ErrorCode::MissingRequiredField, "(document): the document has no root list"});
                }
                worksheet::Content out;
                if (found->head == "kicad_wks") {
                    out.root = worksheet::Root::KicadWorksheet;
                } else if (found->head == "drawing_sheet") {
                    out.root = worksheet::Root::DrawingSheet;
                } else if (found->head == "page_layout") {
                    out.root = worksheet::Root::PageLayout;
                } else {
                    return std::unexpected(Error{
                        ErrorCode::InvalidValue,
                        where("(document)", found->position) + ": (" + found->head + " ...) is not a worksheet; expected (kicad_wks ...)"});
                }
                const List root = withoutComments(*found);
                _root = root.head;
                bindRoot(root, out);
                if (_pc.failed()) {
                    return std::unexpected(*_pc.fatal());
                }
                return out;
            }

        private:
            // --- root ----------------------------------------------------------------------

            /// The declared version: the first child must be a version record, and
            /// of several the last one wins.
            void bindVersion(const List& root, worksheet::Content& out) {
                const bool versioned = out.root != worksheet::Root::PageLayout;
                out.version = versioned ? worksheet::versions::current : 0;
                bool found = false;
                for (std::size_t i = 0; i < root.args.size() && !_pc.failed(); ++i) {
                    const Node& node = root.args[i];
                    if (!node.isList() || node.list().head != "version") {
                        continue;
                    }
                    const List& v = node.list();
                    const std::string path = _root + "/version";
                    if (!found && i != 0) {
                        _pc.report(ErrorCode::InvalidValue, where(path, v.position), "(version ...) must immediately follow " + _root);
                    }
                    found = true;
                    if (const auto version = sx::singleInteger(_c, v, path)) {
                        out.version = *version;
                    }
                }
                if (!found && versioned) {
                    _pc.report(ErrorCode::MissingRequiredField, where(_root, root.position), "(" + _root + " ...) requires a (version ...) record");
                }
                if (out.version > worksheet::versions::current) {
                    _pc.report(ErrorCode::UnsupportedVersion, _root + "/version",
                               "format version " + std::to_string(out.version) + " is newer than the newest supported version " +
                                   std::to_string(worksheet::versions::current));
                }
                _c.version = out.version;
            }

            void bindRoot(const List& root, worksheet::Content& out) {
                // The version decides how items are read, so it is settled first.
                bindVersion(root, out);
                std::size_t itemIndex = 0;
                std::size_t setupIndex = 0;
                for (std::size_t i = 0; i < root.args.size() && !_pc.failed(); ++i) {
                    const Node& node = root.args[i];
                    if (node.isAtom()) {
                        _pc.report(ErrorCode::InvalidValue, where(_root, node.position()), "unexpected " + describe(node) + " in (" + _root + " ...)");
                        out.items.push_back(unrecognized(node));
                        continue;
                    }
                    const List& l = node.list();
                    if (l.head == "version") {
                        continue;
                    }
                    if (l.head == "generator" || l.head == "generator_version") {
                        if (auto v = sx::singleString(_c, l, _root + "/" + l.head)) {
                            detail::sx::generatorMember(out.generator, l.head, std::move(*v));
                        }
                        continue;
                    }
                    if (l.head == "setup") {
                        // Applied in order on top of the settings so far.
                        setup(l, _root + "/setup[" + std::to_string(setupIndex++) + "]", out.setup);
                        continue;
                    }
                    const std::string path = _root + "/" + l.head + "[" + std::to_string(itemIndex) + "]";
                    std::optional<worksheet::Item> item;
                    if (l.head == "line") {
                        item = segment<Line>(l, path);
                    } else if (l.head == "rect") {
                        item = segment<Rectangle>(l, path);
                    } else if (l.head == "polygon") {
                        item = polygon(l, path);
                    } else if (l.head == "bitmap") {
                        item = bitmap(l, path);
                    } else if (l.head == "tbtext") {
                        item = text(l, path);
                    } else {
                        _pc.report(ErrorCode::InvalidValue, where(_root, l.position),
                                   "unknown record (" + l.head + " ...); expected setup, line, rect, polygon, bitmap or tbtext");
                        out.items.push_back(unrecognized(node));
                        continue;
                    }
                    ++itemIndex;
                    if (item) {
                        out.items.push_back(std::move(*item));
                    } else {
                        out.items.push_back(unrecognized(node));  // kept verbatim (lenient)
                    }
                }
            }

            // --- members ---------------------------------------------------------------------

            /// Run the member handlers, keeping unclaimed children in `extra` and
            /// reporting the unknown ones.
            void run(Members& m, std::size_t first, Extra& extra, const std::string& owner) {
                m.run(first, [&](const Node& n) {
                    if (!m.handles(n)) {
                        _pc.report(ErrorCode::InvalidValue, where(m.path(), n.position()), "unknown member " + describe(n) + " in (" + owner + " ...)");
                    }
                    extra.push_back(keep(n));
                });
            }

            // Value members.  A later valid value replaces an earlier one; an invalid
            // one leaves it as it was.

            template <class T>
            void number(Members& m, std::string head, T& out) {
                m.on(std::move(head), [this, &out](const List& l, const std::string& path) {
                    const auto v = sx::singleNumber(_c, l, path);
                    if (v) {
                        out = *v;
                    }
                    return v.has_value();
                });
            }

            /// `(head DEGREES)`.
            void angle(Members& m, std::string head, std::optional<Angled>& out) {
                m.on(std::move(head), [this, &out](const List& l, const std::string& path) {
                    const auto v = sx::singleNumber(_c, l, path);
                    if (v) {
                        out = Angled::degrees(*v);
                    }
                    return v.has_value();
                });
            }

            /// As above, into a plain angle: an absent member leaves `out` as it is.
            void angle(Members& m, std::string head, Angled& out) {
                m.on(std::move(head), [this, &out](const List& l, const std::string& path) {
                    const auto v = sx::singleNumber(_c, l, path);
                    if (v) {
                        out = Angled::degrees(*v);
                    }
                    return v.has_value();
                });
            }

            void integer(Members& m, std::string head, std::optional<std::int64_t>& out) {
                m.on(std::move(head), [this, &out](const List& l, const std::string& path) {
                    const auto v = sx::singleInteger(_c, l, path);
                    if (v) {
                        out = *v;
                    }
                    return v.has_value();
                });
            }

            template <class T>
            void string(Members& m, std::string head, T& out) {
                m.on(std::move(head), [this, &out](const List& l, const std::string& path) {
                    auto v = sx::singleString(_c, l, path);
                    if (v) {
                        out = std::move(*v);
                    }
                    return v.has_value();
                });
            }

            void size(Members& m, std::string head, auto& out) {
                m.on(std::move(head), [this, &out](const List& l, const std::string& path) {
                    const auto v = sx::point(_c, l, path);
                    if (v) {
                        out = Vector2d{v->x(), v->y()};
                    }
                    return v.has_value();
                });
            }

            std::optional<worksheet::Coordinate> coordinate(const List& l, const std::string& path) {
                if (!sx::arity(_c, l, path, 2, 3)) {
                    return std::nullopt;
                }
                const auto x = sx::number(_c, l.args[0], path);
                const auto y = sx::number(_c, l.args[1], path);
                if (!x || !y) {
                    return std::nullopt;
                }
                worksheet::Coordinate out{*x, *y, worksheet::Anchor::RightBottom};
                if (l.args.size() == 3) {
                    const auto anchor = keyword(l.args[2], path, anchors, "anchor");
                    if (!anchor) {
                        return std::nullopt;
                    }
                    out.anchor = *anchor;
                }
                return out;
            }

            /// A coordinate member stored as its position and anchor.
            template <class P>
            void pointMember(Members& m, std::string head, P& out, worksheet::Anchor& anchor) {
                m.on(std::move(head), [this, &out, &anchor](const List& l, const std::string& path) {
                    const auto v = coordinate(l, path);
                    if (v) {
                        out = Vector2d{v->x, v->y};
                        anchor = v->anchor;
                    }
                    return v.has_value();
                });
            }

            /// A grammar keyword: an unquoted atom from `table`.
            template <class E, std::size_t N>
            std::optional<E> keyword(const Node& n, const std::string& path, const std::array<std::pair<std::string_view, E>, N>& table,
                                     std::string_view what) {
                if (n.isAtom() && !n.atom().quoted) {
                    for (const auto& [name, value] : table) {
                        if (n.atom().value == name) {
                            return value;
                        }
                    }
                }
                std::string allowed;
                for (const auto& [name, value] : table) {
                    allowed += (allowed.empty() ? "" : ", ") + std::string(name);
                }
                _pc.report(ErrorCode::InvalidValue, where(path, n.position()),
                           describe(n) + " is not a valid " + std::string(what) + " (expected " + allowed + ", unquoted)");
                return std::nullopt;
            }

            void common(Members& m, worksheet::ItemBase& item) {
                m.allowRepeats();
                string(m, "name", item.name);
                string(m, "comment", item.comment);
                m.on("option", [this, &item](const List& l, const std::string& path) {
                    if (!sx::arity(_c, l, path, 1, 1)) {
                        return false;
                    }
                    const auto pages = keyword(l.args[0], path, pageOptions, "page option");
                    if (pages) {
                        item.pages = *pages;
                    }
                    return pages.has_value();
                });
                m.on("repeat", [this, &item](const List& l, const std::string& path) {
                    auto count = sx::singleInteger(_c, l, path);
                    if (!count) {
                        return false;
                    }
                    if (*count < 1 || *count > 100) {
                        _pc.report(ErrorCode::OutOfRange, where(path, l.position), "repeat count " + std::to_string(*count) + " is not in the range 1..100");
                        if (_pc.failed()) {
                            return false;
                        }
                        count = std::clamp<std::int64_t>(*count, 1, 100);
                    }
                    item.repeat = count;
                    return true;
                });
                number(m, "incrx", item.incrementX);
                number(m, "incry", item.incrementY);
            }

            static geo::Line2d& segmentEnds(Line& line) { return line.line; }

            static geo::Box2d& segmentEnds(Rectangle& rectangle) { return rectangle.box; }

            template <class T>
            std::optional<worksheet::GeometryItem> segment(const List& l, const std::string& path) {
                worksheet::GeometryItem item;
                auto& shape = item.geometry.emplace<T>();
                Members m(_c, l, path);
                common(m, item);
                auto& ends = segmentEnds(shape);
                pointMember(m, "start", ends.start, item.anchor);
                pointMember(m, "end", ends.end, item.endAnchor);
                number(m, "linewidth", shape.lineWidth);
                run(m, 0, item.extra, l.head);
                if (!m.valid()) {
                    return std::nullopt;
                }
                return item;
            }

            std::optional<Color4f> color(const List& l, const std::string& path) {
                const auto c = sx::color(_c, l, path);
                if (!c) {
                    return std::nullopt;
                }
                for (const auto component : {c->r(), c->g(), c->b()}) {
                    if (component < 0 || component > 255) {
                        _pc.report(ErrorCode::OutOfRange, where(path, l.position),
                                   "colour component " + sexpr::formatNumber(component) + " is not in the range 0..255");
                        return std::nullopt;
                    }
                }
                if (c->a() < 0.0 || c->a() > 1.0) {
                    _pc.report(ErrorCode::OutOfRange, where(path, l.position), "opacity " + sexpr::formatNumber(c->a()) + " is not in the range 0..1");
                    return std::nullopt;
                }
                return c;
            }

            /// A `(font ...)` record, applied on top of `f`.
            void font(const List& l, const std::string& path, Font& f) {
                Members m(_c, l, path);
                m.allowRepeats();
                string(m, "face", f.face);
                m.on("size", [this, &f](const List& s, const std::string& at) {
                    const auto v = sx::point(_c, s, at);
                    if (v) {
                        f.width = v->x();
                        f.height = v->y();
                    }
                    return v.has_value();
                });
                number(m, "linewidth", f.thickness);
                m.onAtom("bold", [&f] { f.bold = true; });
                m.onAtom("italic", [&f] { f.italic = true; });
                m.on("color", [this, &f](const List& s, const std::string& at) {
                    const auto v = color(s, at);
                    if (v) {
                        f.color = *v;
                    }
                    return v.has_value();
                });
                run(m, 0, f.extra, "font");
            }

            /// A `(justify ...)` record, applied in order on top of the
            /// alignment `j`: `center` centres both axes.
            bool justify(const List& l, const std::string& path, Justification& j) {
                if (!sx::arity(_c, l, path, 0, l.args.size())) {
                    return false;
                }
                auto horizontal = j.horizontal;
                auto vertical = j.vertical;
                for (const auto& a : l.args) {
                    const std::string& v = a.atom().value;
                    if (a.atom().quoted) {
                        // A quoted word is a string, not a keyword: an error below.
                    } else if (v == "left") {
                        horizontal = HorizontalJustification::Left;
                        continue;
                    } else if (v == "right") {
                        horizontal = HorizontalJustification::Right;
                        continue;
                    } else if (v == "center") {
                        horizontal = HorizontalJustification::Center;
                        vertical = VerticalJustification::Center;
                        continue;
                    } else if (v == "top") {
                        vertical = VerticalJustification::Top;
                        continue;
                    } else if (v == "bottom") {
                        vertical = VerticalJustification::Bottom;
                        continue;
                    }
                    _pc.report(ErrorCode::InvalidValue, where(path, a.position()),
                               describe(a) + " is not a justification (expected left, center, right, top or bottom, unquoted)");
                    return false;
                }
                j.horizontal = horizontal;
                j.vertical = vertical;
                return true;
            }

            std::optional<worksheet::TextItem> text(const List& l, const std::string& path) {
                if (!sx::positional(_c, l, path, 0, "the text")) {
                    return std::nullopt;
                }
                worksheet::TextItem t;
                t.text.text = l.args[0].atom().value;
                if (_c.version < worksheet::versions::firstVersioned) {
                    t.text.text = worksheet::convertLegacyText(t.text.text);
                }
                Members m(_c, l, path);
                common(m, t);
                m.on("pos", [this, &t](const List& pos, const std::string& at) {
                    const auto v = coordinate(pos, at);
                    if (v) {
                        t.placement.position = Point2d{v->x, v->y};
                        t.anchor = v->anchor;
                    }
                    return v.has_value();
                });
                m.on("font", [this, &t](const List& f, const std::string& at) {
                    font(f, at, t.text.font);
                    return true;
                });
                Justification justification = defaultJustification;
                m.on("justify", [this, &justification](const List& j, const std::string& at) { return justify(j, at, justification); });
                angle(m, "rotate", t.placement.angle);
                number(m, "maxlen", t.maxLength);
                number(m, "maxheight", t.maxHeight);
                integer(m, "incrlabel", t.incrementLabel);
                run(m, 1, t.extra, "tbtext");
                if (!m.valid()) {
                    return std::nullopt;
                }
                if (justification != defaultJustification) {
                    t.text.justification = justification;
                }
                return t;
            }

            std::optional<worksheet::GeometryItem> polygon(const List& l, const std::string& path) {
                worksheet::GeometryItem item;
                auto& p = item.geometry.emplace<Polygon>();
                Members m(_c, l, path);
                common(m, item);
                // A rotation without a position is placed at the omitted position, (0 0).
                m.on("pos", [this, &p, &item](const List& pos, const std::string& at) {
                    const auto v = coordinate(pos, at);
                    if (v) {
                        p.placement.emplace(geo::RigidTransform{{v->x, v->y}, p.placement ? p.placement->angle : Angled::degrees(0.0)});
                        item.anchor = v->anchor;
                    }
                    return v.has_value();
                });
                m.on("rotate", [this, &p](const List& rotate, const std::string& at) {
                    const auto v = sx::singleNumber(_c, rotate, at);
                    if (v) {
                        p.placement.emplace(geo::RigidTransform{p.placement ? p.placement->position : Point2d{}, Angled::degrees(*v)});
                    }
                    return v.has_value();
                });
                number(m, "linewidth", p.lineWidth);
                m.on("pts", [this, &p](const List& points, const std::string& at) {
                    std::vector<Point2d> contour;
                    for (std::size_t i = 0; i < points.args.size(); ++i) {
                        const Node& a = points.args[i];
                        if (!a.isList() || a.list().head != "xy") {
                            _pc.report(ErrorCode::InvalidValue, where(at, a.position()), "(pts ...) contains only (xy X Y) points, found " + describe(a));
                            return false;
                        }
                        const auto point = sx::point(_c, a.list(), at + "/xy[" + std::to_string(i) + "]");
                        if (!point) {
                            return false;
                        }
                        contour.push_back(*point);
                    }
                    if (contour.size() < 3) {
                        _pc.report(ErrorCode::InvalidDimensions, where(at, points.position),
                                   "a polygon contour needs at least three points, found " + std::to_string(contour.size()));
                        return false;
                    }
                    p.contours.push_back(geo::Polygon2d{std::move(contour)});
                    return true;
                });
                run(m, 0, item.extra, "polygon");
                if (!m.valid()) {
                    return std::nullopt;
                }
                return item;
            }

            /// Store the encoded image. The drawing backend validates and decodes it.
            bool setImage(Bitmap& b, std::vector<std::uint8_t> bytes, const List& l, const std::string& path) {
                if (bytes.empty()) {
                    _pc.report(ErrorCode::InvalidValue, where(path, l.position),
                               "the image data is empty");
                    if (_pc.failed()) {
                        return false;
                    }
                }
                b.data = std::move(bytes);
                return true;
            }

            std::optional<worksheet::GeometryItem> bitmap(const List& l, const std::string& path) {
                worksheet::GeometryItem item;
                auto& b = item.geometry.emplace<Bitmap>();
                Members m(_c, l, path);
                common(m, item);
                pointMember(m, "pos", b.position, item.anchor);
                number(m, "scale", b.scale);
                // Historical input with no effect: checked, then dropped.
                m.on("linewidth", [this](const List& w, const std::string& at) { return sx::singleNumber(_c, w, at).has_value(); });
                m.on("data", [&](const List& d, const std::string& at) {
                    std::string text;
                    for (const auto& a : d.args) {
                        if (!a.isAtom()) {
                            _pc.report(ErrorCode::InvalidValue, where(at, a.position()), "(data ...) holds base64 chunks, found " + describe(a));
                            return false;
                        }
                        text += a.atom().value;
                    }
                    auto bytes = detail::decodeBase64(text);
                    if (!bytes) {
                        _pc.report(ErrorCode::InvalidValue, where(at, d.position), "the image data is not valid base64");
                        return false;
                    }
                    return setImage(b, std::vector<std::uint8_t>(bytes->begin(), bytes->end()), d, at);
                });
                m.on("pngdata", [&](const List& d, const std::string& at) {
                    auto bytes = hexImage(d, at);
                    return bytes && setImage(b, std::move(*bytes), d, at);
                });
                run(m, 0, item.extra, "bitmap");
                if (!m.valid()) {
                    return std::nullopt;
                }
                if (!sx::childIndex(l, "data") && !sx::childIndex(l, "pngdata")) {
                    _pc.report(ErrorCode::MissingRequiredField, where(path, l.position), "the bitmap has no image data");
                    if (_pc.failed()) {
                        return std::nullopt;
                    }
                }
                return item;
            }

            /// `(pngdata (data HEX-BYTE-TEXT ...) ...)`: the bytes of every data
            /// record in order, hexadecimal digit pairs with whitespace ignored.
            std::optional<std::vector<std::uint8_t>> hexImage(const List& l, const std::string& path) {
                std::vector<std::uint8_t> out;
                for (std::size_t i = 0; i < l.args.size(); ++i) {
                    const Node& record = l.args[i];
                    const std::string at = path + "/data[" + std::to_string(i) + "]";
                    if (!record.isList() || record.list().head != "data") {
                        _pc.report(ErrorCode::InvalidValue, where(path, record.position()),
                                   "(pngdata ...) contains only (data ...) records, found " + describe(record));
                        return std::nullopt;
                    }
                    const List& data = record.list();
                    if (!sx::arity(_c, data, at, 0, data.args.size())) {
                        return std::nullopt;
                    }
                    std::string digits;
                    for (const auto& a : data.args) {
                        for (const char ch : a.atom().value) {
                            if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n') {
                                continue;
                            }
                            if (!std::isxdigit(static_cast<unsigned char>(ch))) {
                                _pc.report(ErrorCode::InvalidValue, where(at, a.position()), "image data contains a character that is not a hexadecimal digit");
                                return std::nullopt;
                            }
                            digits.push_back(ch);
                        }
                    }
                    if (digits.size() % 2 != 0) {
                        _pc.report(ErrorCode::InvalidValue, where(at, data.position), "image data has an odd number of hexadecimal digits");
                        return std::nullopt;
                    }
                    for (std::size_t j = 0; j < digits.size(); j += 2) {
                        unsigned value = 0;
                        std::from_chars(digits.data() + j, digits.data() + j + 2, value, 16);
                        out.push_back(static_cast<std::uint8_t>(value));
                    }
                }
                return out;
            }

            /// A `(setup ...)` record, applied on top of `s`.
            void setup(const List& l, const std::string& path, worksheet::Setup& s) {
                Members m(_c, l, path);
                m.allowRepeats();
                size(m, "textsize", s.textSize);
                number(m, "linewidth", s.lineWidth);
                number(m, "textlinewidth", s.textLineWidth);
                number(m, "left_margin", s.leftMargin);
                number(m, "right_margin", s.rightMargin);
                number(m, "top_margin", s.topMargin);
                number(m, "bottom_margin", s.bottomMargin);
                run(m, 0, s.extra, "setup");
            }

            detail::ParseContext& _pc;
            sx::BindContext _c;
            std::string _root;
        };

        Result<ReadResult<worksheet::Content>> bindWorksheet(const std::vector<Node>& document, Validation validation) {
            detail::ParseContext pc(validation);
            auto bound = Binder(pc).document(document);
            if (!bound) {
                return std::unexpected(std::move(bound.error()));
            }
            return ReadResult<worksheet::Content>{std::move(*bound), pc.takeDiagnostics()};
        }

        template <class T>
        Result<T> stripDiagnostics(Result<ReadResult<T>> result) {
            if (!result) {
                return std::unexpected(std::move(result.error()));
            }
            return std::move(result->value);
        }

    }  // namespace

    Result<ReadResult<worksheet::Content>> parseWorksheet(std::string_view text, Validation validation) {
        if (text.starts_with("\xEF\xBB\xBF")) {
            text.remove_prefix(3);  // UTF-8 byte-order mark
        }
        auto document = sexpr::parse(text);
        if (!document) {
            return std::unexpected(document.error());
        }
        return bindWorksheet(*document, validation);
    }

    Result<worksheet::Content> parseWorksheet(std::string_view text) {
        return stripDiagnostics(parseWorksheet(text, Validation::Strict));
    }

}  // namespace qicad
