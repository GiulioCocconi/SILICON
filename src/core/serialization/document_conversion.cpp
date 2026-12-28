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

#include "document_conversion.hpp"

#include <format>
#include <map>
#include <ranges>
#include <stdexcept>
#include <unordered_set>
#include <utility>

#include <core/circuitDocument.hpp>
#include <core/memory.hpp>
#include <core/serialization/component_registry.hpp>
#include <core/serialization/verilog.hpp>
#include <core/serialization/yosys/netlist.hpp>
#include <core/serialization/yosys/yosys_tool.hpp>
#include <core/sourceFile.hpp>

namespace SILICON::conversion {
namespace {

  using SILICON::project::Document;
  using SILICON::project::DocumentType;

  struct YosysDesign {
    std::string                           json;
    SILICON::yosys::ModuleDependencyGraph modules;
  };

  [[nodiscard]] std::string withCircuitModuleNames(std::string json)
  {
    auto                               design  = SILICON::yosys::Json::parse(json);
    auto&                              modules = design.at("modules");
    std::unordered_set<std::string>    reserved;
    std::map<std::string, std::string> replacements;
    for (const auto& [name, _module] : modules.items()) {
      reserved.insert(name);
      if (SILICON::project::isValidDocumentSlug(name))
        continue;
      std::string candidate = name;
      for (char& c : candidate)
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')
              || c == '_'))
          c = '_';
      if (candidate.empty())
        candidate = "module";
      if (candidate.front() >= '0' && candidate.front() <= '9')
        candidate.insert(0, "module_");
      replacements.emplace(name, std::move(candidate));
    }
    if (replacements.empty())
      return json;

    // Allocate in name order so suffixes are stable across JSON object orderings.
    for (auto& [_name, replacement] : replacements) {
      const auto base = replacement;
      for (std::size_t suffix = 2; reserved.contains(replacement); ++suffix)
        replacement = std::format("{}_{}", base, suffix);
      reserved.insert(replacement);
    }
    for (auto& module : modules)
      for (auto& cell : module.at("cells"))
        if (const auto replacement =
                replacements.find(cell.at("type").get<std::string>());
            replacement != replacements.end())
          cell["type"] = replacement->second;

    auto renamed = SILICON::yosys::Json::object();
    for (auto& [name, module] : modules.items()) {
      const auto replacement = replacements.find(name);
      renamed[replacement == replacements.end() ? name : replacement->second] =
          std::move(module);
    }
    modules = std::move(renamed);
    return design.dump();
  }

  PreparedSemanticConversion
  prepareCircuitToVerilog(const Document&                         source,
                          const std::span<const Document>         projectDocuments,
                          const SILICON::core::ComponentRegistry& registry,
                          const SILICON::core::CircuitResolver&   resolver,
                          const SILICON::yosys::ToolOptions&      options)
  {
    const auto slug = SILICON::project::documentSlugForPath(source.getPath());
    if (source.getType() != DocumentType::Circuit || !slug)
      throw std::invalid_argument("Only circuits can be converted to Verilog");

    auto circuit = SILICON::core::deserializeCircuitDocument(source.getContents(),
                                                             registry, &resolver);
    for (const auto& [component, vertex] : circuit.getComponentToVertex()) {
      const auto memory = std::dynamic_pointer_cast<SILICON::core::Memory>(
          circuit.getComponentByVertexId(vertex));
      if (!memory)
        continue;
      const auto slug = memory->getPropertyValue<std::string>("binaryContents");
      std::shared_ptr<const std::vector<std::uint8_t>> snapshot;
      if (slug && !slug->empty()) {
        const auto path =
            SILICON::project::documentPathForSlug(DocumentType::RawBinary, *slug);
        for (const auto& document : projectDocuments)
          if (document.getPath() == path)
            snapshot = std::make_shared<const std::vector<std::uint8_t>>(
                document.getContents<std::vector<std::uint8_t>>());
      }
      memory->refreshBinaryContents(std::move(snapshot));
    }

    const auto path = SILICON::project::documentPathForSlug(DocumentType::Verilog, *slug);
    return {
        .choices = {},
        .execute =
            [path, slug = *slug, options,
             circuit = std::move(circuit)](const std::span<const std::string> selected) {
              if (!selected.empty())
                throw std::invalid_argument(
                    "Circuit-to-Verilog conversion does not accept selections");
              std::vector<SemanticDocument> documents;
              documents.push_back(
                  {.path    = path,
                   .payload = VerilogSource{
                       .contents = SILICON::verilog::write(circuit, slug, options)}});
              return SemanticConversionResult{.documents    = std::move(documents),
                                              .activatePath = path};
            },
    };
  }

  PreparedSemanticConversion
  prepareVerilogToCircuits(const Document&                    source,
                           const std::span<const Document>    projectDocuments,
                           const SILICON::yosys::ToolOptions& options)
  {
    if (source.getType() != DocumentType::Verilog)
      throw std::invalid_argument("Only Verilog files can be converted to circuits");

    std::vector<SILICON::core::SourceFile> sources;
    for (const auto& document : projectDocuments) {
      if (document.getType() == DocumentType::Verilog)
        sources.push_back(
            {.path = document.getPath(), .contents = document.getContents()});
    }

    YosysDesign design{
        .json    = withCircuitModuleNames(SILICON::yosys::elaborateHierarchy(
            SILICON::verilog::read(sources, source.getPath(), options), options)),
        .modules = {},
    };
    design.modules = SILICON::yosys::moduleDependencyGraph(design.json);
    if (design.modules.modules().empty())
      throw std::runtime_error("Verilog source must declare at least one module");

    const auto allModules = design.modules.modules();
    static_cast<void>(design.modules.dependencyOrder(allModules));

    std::vector<ConversionChoice> choices;
    choices.reserve(allModules.size());
    for (const auto& module : allModules) {
      choices.push_back({.id           = module,
                         .label        = module,
                         .dependencies = design.modules.dependenciesOf(module)});
    }

    return {
        .choices = std::move(choices),
        .execute =
            [design = std::move(design)](const std::span<const std::string> selected) {
              if (selected.empty())
                throw std::invalid_argument("At least one module must be selected");

              const std::vector<std::string> roots(selected.begin(), selected.end());
              const auto exportOrder = design.modules.dependencyOrder(roots);

              std::vector<SemanticDocument> generated;
              generated.reserve(exportOrder.size());
              for (const auto& module : exportOrder) {
                if (!SILICON::project::isValidDocumentSlug(module)) {
                  throw std::runtime_error(std::format(
                      "Verilog module '{}' cannot be used as a project circuit name",
                      module));
                }
                auto circuit = SILICON::yosys::deserialize(design.json, module);
                for (const auto& [component, vertex] : circuit.getComponentToVertex()) {
                  const auto memory = std::dynamic_pointer_cast<SILICON::core::Memory>(
                      circuit.getComponentByVertexId(vertex));
                  if (!memory)
                    continue;
                  const auto slug =
                      memory->getPropertyValue<std::string>("binaryContents");
                  const auto contents = memory->binaryContentsSnapshot();
                  if (!contents && (!slug || slug->empty()))
                    continue;
                  if (!slug || !contents)
                    throw std::runtime_error("Imported memory has no binary contents");
                  const auto path = SILICON::project::documentPathForSlug(
                      DocumentType::RawBinary, *slug);
                  const auto existing =
                      std::ranges::find_if(generated, [&](const SemanticDocument& item) {
                        return item.path == path;
                      });
                  if (existing == generated.end())
                    generated.push_back(
                        {.path = path, .payload = BinarySource{*contents}});
                  else if (std::get<BinarySource>(existing->payload).contents
                           != *contents)
                    throw std::runtime_error("Conflicting memory binary document names");
                }
                generated.push_back({
                    .path = SILICON::project::documentPathForSlug(DocumentType::Circuit,
                                                                  module),
                    .payload = std::move(circuit),
                });
              }

              return SemanticConversionResult{
                  .documents    = std::move(generated),
                  .activatePath = SILICON::project::documentPathForSlug(
                      DocumentType::Circuit, roots.front()),
              };
            },
    };
  }

}  // namespace

PreparedSemanticConversion
prepareDocumentConversion(const Document& source, const DocumentType target,
                          const std::span<const Document>         projectDocuments,
                          const SILICON::core::ComponentRegistry& registry,
                          const SILICON::core::CircuitResolver&   resolver,
                          const SILICON::yosys::ToolOptions&      options)
{
  if (source.getType() == DocumentType::Circuit && target == DocumentType::Verilog)
    return prepareCircuitToVerilog(source, projectDocuments, registry, resolver, options);
  if (source.getType() == DocumentType::Verilog && target == DocumentType::Circuit)
    return prepareVerilogToCircuits(source, projectDocuments, options);
  throw std::invalid_argument("The selected document has no registered conversion");
}

}  // namespace SILICON::conversion
