#pragma once

#include <string>
#include <string_view>

namespace SILICON::project {

struct ProjectFile;

namespace detail {

  // Project text wraps this stored archive in a single DEFLATE stream.
  [[nodiscard]] std::string writeStoredProjectArchive(const ProjectFile& projectFile);
  [[nodiscard]] ProjectFile readStoredProjectArchive(std::string_view bytes);

}  // namespace detail
}  // namespace SILICON::project
