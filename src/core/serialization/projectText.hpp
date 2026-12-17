#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace SILICON::project {

struct ProjectFile;

inline constexpr std::size_t MAX_PROJECT_TEXT_ARCHIVE_BYTES    = 8 * 1024 * 1024;
inline constexpr std::size_t MAX_PROJECT_TEXT_COMPRESSED_BYTES = 9 * 1024 * 1024;
inline constexpr std::size_t MAX_PROJECT_TEXT_LENGTH =
    ((MAX_PROJECT_TEXT_COMPRESSED_BYTES + 1) * 4 + 2) / 3;

/// Encodes a project as compressed Base64URL text. Throws on serialization or size
/// errors.
[[nodiscard]] std::string encodeProjectText(const ProjectFile& projectFile);

/// Decodes compressed Base64URL text. Throws if the text or project archive is invalid.
[[nodiscard]] ProjectFile decodeProjectText(std::string_view text);

}  // namespace SILICON::project
