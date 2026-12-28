/*
  Copyright (c) 2026. Giulio Cocconi

  This program is free software: you can redistribute it and/or modify
  it under the terms of the GNU General Public License as published by
  the Free Software Foundation, either version 3 of the License, or
  (at your option) any later version.

  This program is distributed in the hope that it will be useful,
  but WITHOUT ANY WARRANTY; without even the implied warranty of
  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
  GNU General Public License for more details.

  You should have received a copy of the GNU General Public License
  along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#pragma once

#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include <core/sourceFile.hpp>

namespace SILICON::yosys {

struct ToolOptions {
  std::optional<std::filesystem::path> executable;
  std::optional<std::filesystem::path> technologyLibraryDirectory;
#ifndef __EMSCRIPTEN__
  std::filesystem::path ossCadSuitePath{};
#endif
};

struct ScriptResult {
  std::string standardOutput;
  std::string standardError;
};

[[nodiscard]] ScriptResult runScript(std::string_view   script,
                                     const ToolOptions& options = {});

/** Read Verilog, resolve parameterized instances, and return raw Yosys JSON. */
[[nodiscard]] std::string readVerilog(std::string_view   source,
                                      const ToolOptions& options = {});
[[nodiscard]] std::string readVerilog(std::span<const SILICON::core::SourceFile> sources,
                                      std::string_view   entryPath,
                                      const ToolOptions& options = {});

/** Legalize raw Yosys JSON into the canonical subset accepted by deserialize. */
[[nodiscard]] std::string elaborateHierarchy(std::string_view   json,
                                             const ToolOptions& options = {});

/** Run the Yosys Verilog backend and return its raw source output. */
[[nodiscard]] std::string writeVerilog(std::string_view   json,
                                       const ToolOptions& options = {});

}  // namespace SILICON::yosys
