/// @file
/// Reading and writing S-expressions: see Detail/SExpression.hpp.
#include "Detail/SExpression.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <optional>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "Detail/Reader.hpp"

namespace qicad::sexpr {

    // --- model helpers -------------------------------------------------------------

    List& List::add(Node node) {
        args.push_back(std::move(node));
        return *this;
    }

    List& List::symbol(std::string text) {
        return add(Atom::symbol(std::move(text)));
    }

    List& List::string(std::string text) {
        return add(Atom::string(std::move(text)));
    }

    List& List::number(double value) {
        return add(Atom::symbol(formatNumber(value)));
    }

    List& List::integer(std::int64_t value) {
        return add(Atom::symbol(std::to_string(value)));
    }

    Position Node::position() const {
        return std::visit([](const auto& v) { return v.position; }, value);
    }

    // --- numbers -------------------------------------------------------------------

    bool isNumber(std::string_view text) noexcept {
        std::size_t i = 0;
        if (i < text.size() && (text[i] == '+' || text[i] == '-')) {
            ++i;
        }
        std::size_t digits = 0;
        while (i < text.size() && text[i] >= '0' && text[i] <= '9') {
            ++i;
            ++digits;
        }
        if (i < text.size() && text[i] == '.') {
            ++i;
            while (i < text.size() && text[i] >= '0' && text[i] <= '9') {
                ++i;
                ++digits;
            }
        }
        if (digits == 0) {
            return false;
        }
        if (i < text.size() && (text[i] == 'e' || text[i] == 'E')) {
            ++i;
            if (i < text.size() && (text[i] == '+' || text[i] == '-')) {
                ++i;
            }
            std::size_t exponentDigits = 0;
            while (i < text.size() && text[i] >= '0' && text[i] <= '9') {
                ++i;
                ++exponentDigits;
            }
            if (exponentDigits == 0) {
                return false;
            }
        }
        return i == text.size();
    }

    bool is_integer(std::string_view text) noexcept {
        std::size_t i = 0;
        if (i < text.size() && (text[i] == '+' || text[i] == '-')) {
            ++i;
        }
        if (i == text.size()) {
            return false;
        }
        for (; i < text.size(); ++i) {
            if (text[i] < '0' || text[i] > '9') {
                return false;
            }
        }
        return true;
    }

    std::string formatNumber(double value) {
        if (value == 0.0) {
            return "0";  // also normalises negative zero
        }
        std::array<char, 400> buffer{};
        const auto result = std::to_chars(buffer.data(), buffer.data() + buffer.size(), value, std::chars_format::fixed);
        if (result.ec != std::errc{}) {
            return "0";
        }
        return {buffer.data(), result.ptr};
    }

    std::string formatNumber(float value) {
        if (value == 0.0f) {
            return "0";
        }
        std::array<char, 64> buffer{};
        const auto result = std::to_chars(buffer.data(), buffer.data() + buffer.size(), value, std::chars_format::fixed);
        if (result.ec != std::errc{}) {
            return "0";
        }
        return {buffer.data(), result.ptr};
    }

    // --- parser --------------------------------------------------------------------

    namespace {

        std::string location(std::size_t line, std::size_t column) {
            return "line " + std::to_string(line) + ", column " + std::to_string(column);
        }

        bool isSeparator(char ch) noexcept {
            return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n';
        }

        bool isDelimiter(char ch) noexcept {
            return isSeparator(ch) || ch == '(' || ch == ')';
        }

        int hexValue(char ch) noexcept {
            if (ch >= '0' && ch <= '9') {
                return ch - '0';
            }
            if (ch >= 'a' && ch <= 'f') {
                return ch - 'a' + 10;
            }
            if (ch >= 'A' && ch <= 'F') {
                return ch - 'A' + 10;
            }
            return -1;
        }

        /// Makes nodes of text.
        class Parser {
        public:
            Parser(std::string_view text, const ParseOptions& options) : _text(text), _options(options) {}

            Result<std::vector<Node>> run() {
                std::vector<Node> top;
                // Stack of open lists; `top` collects completed top-level nodes.
                std::vector<List> stack;
                const auto emit = [&](Node node) {
                    if (stack.empty()) {
                        top.push_back(std::move(node));
                    } else {
                        stack.back().args.push_back(std::move(node));
                    }
                };

                while (true) {
                    skipSeparators();
                    if (_position >= _text.size()) {
                        break;
                    }
                    const char ch = _text[_position];
                    if (ch == '#' && _atLineStart) {
                        emit(readComment());
                        continue;
                    }
                    _atLineStart = false;
                    const Position here = position();
                    if (ch == '(') {
                        if (stack.size() >= 128) {
                            return fail(here, "S-expression nesting exceeds 128 lists");
                        }
                        ++_position;
                        ++_column;
                        skipToHead();
                        if (_position >= _text.size()) {
                            return fail(here, "unterminated list");
                        }
                        if (_text[_position] == '(' || _text[_position] == ')' || _text[_position] == '"') {
                            if (!_options.allowHeadlessLists) {
                                return fail(position(), "a list must begin with a head atom");
                            }
                            // A list with no head: its first element is an argument.
                            List list;
                            list.position = here;
                            list.args = std::move(_pendingComments);
                            _pendingComments.clear();
                            stack.push_back(std::move(list));
                            continue;
                        }
                        List list(readAtomText());
                        list.position = here;
                        // Comments seen between "(" and the head belong to the list.
                        list.args = std::move(_pendingComments);
                        _pendingComments.clear();
                        stack.push_back(std::move(list));
                        continue;
                    }
                    if (ch == ')') {
                        if (stack.empty()) {
                            return fail(here, "unexpected \")\"");
                        }
                        ++_position;
                        ++_column;
                        List done = std::move(stack.back());
                        stack.pop_back();
                        emit(Node(std::move(done)));
                        continue;
                    }
                    if (stack.empty()) {
                        return fail(here, "atoms and strings must be inside a list");
                    }
                    if (ch == '"') {
                        auto string = readString();
                        if (!string) {
                            return std::unexpected(string.error());
                        }
                        emit(Node(std::move(*string)));
                    } else {
                        Atom atom{readAtomText(), false, here};
                        emit(Node(std::move(atom)));
                    }
                }
                if (!stack.empty()) {
                    return fail(stack.back().position, "list \"(" + stack.back().head + "\" is not closed");
                }
                return top;
            }

        private:
            Position position() const { return Position{_line, _column}; }

            Result<std::vector<Node>> fail(Position at, std::string detail) {
                return std::unexpected(Error{ErrorCode::InvalidSyntax, location(at.line, at.column) + ": " + detail});
            }

            void advanceNewline() {
                ++_line;
                _column = 1;
                _atLineStart = true;
            }

            void skipSeparators() {
                while (_position < _text.size() && isSeparator(_text[_position])) {
                    if (_text[_position] == '\n') {
                        advanceNewline();
                    } else {
                        ++_column;
                    }
                    ++_position;
                }
            }

            // Between "(" and the head, comments are possible on their own lines.
            void skipToHead() {
                while (true) {
                    skipSeparators();
                    if (_position < _text.size() && _text[_position] == '#' && _atLineStart) {
                        _pendingComments.push_back(readComment());
                        continue;
                    }
                    break;
                }
                _atLineStart = false;
            }

            Node readComment() {
                const Position here = position();
                const std::size_t start = _position + 1;
                while (_position < _text.size() && _text[_position] != '\n') {
                    ++_position;
                }
                std::size_t end = _position;
                if (end > start && _text[end - 1] == '\r') {
                    --end;
                }
                _column += _position - (start - 1);
                return Node(Comment{std::string(_text.substr(start, end - start)), here});
            }

            std::string readAtomText() {
                const std::size_t start = _position;
                while (_position < _text.size() && !isDelimiter(_text[_position])) {
                    ++_position;
                }
                _column += _position - start;
                return std::string(_text.substr(start, _position - start));
            }

            Result<Atom> readString() {
                const Position here = position();
                ++_position;  // opening quote
                ++_column;
                std::string value;
                while (true) {
                    if (_position >= _text.size()) {
                        return std::unexpected(Error{ErrorCode::InvalidSyntax, location(here.line, here.column) + ": unterminated string"});
                    }
                    const char ch = _text[_position];
                    if (ch == '\n' || ch == '\r') {
                        return std::unexpected(Error{ErrorCode::InvalidSyntax, location(_line, _column) + ": raw line break inside a quoted string"});
                    }
                    if (ch == '"') {
                        ++_position;
                        ++_column;
                        break;
                    }
                    if (ch != '\\') {
                        value.push_back(ch);
                        ++_position;
                        ++_column;
                        continue;
                    }
                    // Escape sequence.
                    const Position escapeAt = position();
                    ++_position;
                    ++_column;
                    if (_position >= _text.size()) {
                        return std::unexpected(Error{ErrorCode::InvalidSyntax, location(escapeAt.line, escapeAt.column) + ": unterminated escape"});
                    }
                    const char e = _text[_position];
                    char decoded = 0;
                    bool simple = true;
                    switch (e) {
                        case '"':
                            decoded = '"';
                            break;
                        case '\\':
                            decoded = '\\';
                            break;
                        case 'a':
                            decoded = '\a';
                            break;
                        case 'b':
                            decoded = '\b';
                            break;
                        case 'f':
                            decoded = '\f';
                            break;
                        case 'n':
                            decoded = '\n';
                            break;
                        case 'r':
                            decoded = '\r';
                            break;
                        case 't':
                            decoded = '\t';
                            break;
                        case 'v':
                            decoded = '\v';
                            break;
                        default:
                            simple = false;
                            break;
                    }
                    if (simple) {
                        value.push_back(decoded);
                        ++_position;
                        ++_column;
                        continue;
                    }
                    if (e >= '0' && e <= '7') {
                        int code = 0;
                        int count = 0;
                        while (count < 3 && _position < _text.size() && _text[_position] >= '0' && _text[_position] <= '7') {
                            code = code * 8 + (_text[_position] - '0');
                            ++_position;
                            ++_column;
                            ++count;
                        }
                        if (code > 0xFF && _options.wrapOctalEscapes) {
                            code &= 0xFF;
                        }
                        if (code > 0xFF) {
                            return std::unexpected(
                                Error{ErrorCode::InvalidSyntax, location(escapeAt.line, escapeAt.column) + ": octal escape exceeds one byte"});
                        }
                        value.push_back(static_cast<char>(code));
                        continue;
                    }
                    if (e == 'x') {
                        ++_position;
                        ++_column;
                        int code = 0;
                        int count = 0;
                        while (count < 2 && _position < _text.size() && hexValue(_text[_position]) >= 0) {
                            code = code * 16 + hexValue(_text[_position]);
                            ++_position;
                            ++_column;
                            ++count;
                        }
                        if (count == 0 && _options.keepUnknownEscapes) {
                            value += "\\x";
                            continue;
                        }
                        if (count == 0) {
                            return std::unexpected(
                                Error{ErrorCode::InvalidSyntax, location(escapeAt.line, escapeAt.column) + ": \\x must be followed by a hexadecimal digit"});
                        }
                        value.push_back(static_cast<char>(code));
                        continue;
                    }
                    if (_options.keepUnknownEscapes) {
                        value.push_back('\\');  // the next character is read normally
                        continue;
                    }
                    return std::unexpected(
                        Error{ErrorCode::InvalidSyntax, location(escapeAt.line, escapeAt.column) + ": unknown escape \"\\" + std::string(1, e) + "\""});
                }
                if (_position < _text.size() && !isDelimiter(_text[_position])) {
                    return std::unexpected(Error{
                        ErrorCode::InvalidSyntax, location(_line, _column) + ": a quoted string must be followed by a "
                                                                             "separator or parenthesis"});
                }
                return Atom{std::move(value), true, here};
            }

            std::string_view _text;
            ParseOptions _options;
            std::size_t _position = 0;
            std::size_t _line = 1;
            std::size_t _column = 1;
            bool _atLineStart = true;
            std::vector<Node> _pendingComments;
        };

        /// Line and column of byte offset `offset` (for encoding errors).
        Position positionOf(std::string_view text, std::size_t offset) {
            Position p{1, 1};
            for (std::size_t i = 0; i < offset && i < text.size(); ++i) {
                if (text[i] == '\n') {
                    ++p.line;
                    p.column = 1;
                } else {
                    ++p.column;
                }
            }
            return p;
        }

        /// Byte offset of the first invalid UTF-8 sequence, if any.
        std::optional<std::size_t> firstInvalidUtf8(std::string_view text) {
            if (detail::isValidUtf8(text)) {
                return std::nullopt;
            }
            // Narrow down by validating growing prefixes at character boundaries.
            std::size_t good = 0;
            std::size_t i = 0;
            while (i < text.size()) {
                std::size_t length = 1;
                const auto lead = static_cast<unsigned char>(text[i]);
                if (lead >= 0xF0) {
                    length = 4;
                } else if (lead >= 0xE0) {
                    length = 3;
                } else if (lead >= 0xC0) {
                    length = 2;
                }
                if (i + length > text.size() || !detail::isValidUtf8(text.substr(i, length))) {
                    return i;
                }
                i += length;
                good = i;
            }
            return good;
        }

    }  // namespace

    Result<std::vector<Node>> parse(std::string_view text) {
        return parse(text, ParseOptions{});
    }

    Result<std::vector<Node>> parse(std::string_view text, const ParseOptions& options) {
        if (text.starts_with("\xEF\xBB\xBF")) {
            text.remove_prefix(3);  // UTF-8 byte-order mark
        }
        if (const auto bad = firstInvalidUtf8(text)) {
            const Position p = positionOf(text, *bad);
            return std::unexpected(Error{ErrorCode::InvalidEncoding, location(p.line, p.column) + ": text is not valid UTF-8"});
        }
        return Parser(text, options).run();
    }

}  // namespace qicad::sexpr
