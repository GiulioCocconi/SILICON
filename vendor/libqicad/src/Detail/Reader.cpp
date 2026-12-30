#include "Detail/Reader.hpp"

namespace qicad::detail {

    bool isValidUtf8(std::string_view text) noexcept {
        std::size_t i = 0;
        const std::size_t n = text.size();
        while (i < n) {
            const auto lead = static_cast<unsigned char>(text[i]);
            if (lead < 0x80) {
                ++i;
                continue;
            }
            std::size_t length = 0;
            char32_t cp = 0;
            char32_t minimum = 0;
            if ((lead & 0xE0U) == 0xC0U) {
                length = 2;
                cp = lead & 0x1FU;
                minimum = 0x80;
            } else if ((lead & 0xF0U) == 0xE0U) {
                length = 3;
                cp = lead & 0x0FU;
                minimum = 0x800;
            } else if ((lead & 0xF8U) == 0xF0U) {
                length = 4;
                cp = lead & 0x07U;
                minimum = 0x10000;
            } else {
                return false;
            }
            if (n - i < length) {
                return false;
            }
            for (std::size_t k = 1; k < length; ++k) {
                const auto cont = static_cast<unsigned char>(text[i + k]);
                if ((cont & 0xC0U) != 0x80U) {
                    return false;
                }
                cp = (cp << 6U) | (cont & 0x3FU);
            }
            if (cp < minimum || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) {
                return false;
            }
            i += length;
        }
        return true;
    }

    void ParseContext::report(ErrorCode code, std::string_view path, std::string_view detail) {
        Error error{code, std::string(path) + ": " + std::string(detail)};
        if (lenient()) {
            _diagnostics.push_back(std::move(error));
        } else if (!_fatal) {
            _fatal = std::move(error);
        }
    }

}  // namespace qicad::detail
