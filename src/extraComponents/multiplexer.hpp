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

#include <string>
#include <string_view>
#include <vector>

#include <core/component.hpp>
#include <core/wire.hpp>

namespace SILICON::extra {
using namespace SILICON::core;

class Multiplexer : public Component {
private:
  std::vector<unsigned short> selectionTable;

public:
  void setProperties(const PropertyMap& values) override;
  [[nodiscard]] std::vector<PortDescription> portDescriptions() const override;
  [[nodiscard]] std::vector<DocumentationConfiguration>
  documentationConfigurations() const override;

  static constexpr std::string_view Type = "Multiplexer";

  enum class Inputs : unsigned int {
    FirstLane = 0,
  };

  enum class Outputs : unsigned int {
    Out = 0,
  };

  std::string_view  typeName() const override { return Type; }
  ComponentMetadata metadata() const override
  {
    return {.displayName             = "Multiplexer",
            .description             = "Selects one input bus using a selection bus.",
            .category                = ComponentCategory::Multiplexers,
            .configurationProperties = {"selectionSize", "busSize", "selectionTable"}};
  }

  Multiplexer();
  Multiplexer(Bus data, Bus selection, Wire_ptr output);

  int setSelectionSize(int selectionSize);
  int setBusSize(int busSize);

  /** Optional comma-separated data-port indices, one per binary selector value.
   * Empty uses the ordinary one-data-port-per-value layout.
   */
  std::string setSelectionTable(const std::string& specification);
  [[nodiscard]] const std::vector<unsigned short>& selectionTableIndices() const
  {
    return selectionTable;
  }

  void simulate(SILICON::simulation::Simulator& sim) override;
  void serializeYosys(SILICON::yosys::SerializationContext& context) const override;
};

class Demultiplexer : public Component {
public:
  [[nodiscard]] std::vector<PortDescription> portDescriptions() const override;
  [[nodiscard]] std::vector<DocumentationConfiguration>
  documentationConfigurations() const override;

  static constexpr std::string_view Type = "Demultiplexer";

  enum class Inputs : unsigned int {
    Data      = 0,
    Selection = 1,
  };

  enum class Outputs : unsigned int {
    Out = 0,
  };

  std::string_view  typeName() const override { return Type; }
  ComponentMetadata metadata() const override
  {
    return {.displayName = "Demultiplexer",
            .description =
                "Routes one data bit to one output selected by a selection bus.",
            .category                = ComponentCategory::Multiplexers,
            .configurationProperties = {"selectionSize", "busSize"}};
  }

  Demultiplexer();
  Demultiplexer(Bus data, Bus selection, Bus output);

  int setSelectionSize(int selectionSize);
  int setBusSize(int busSize);

  void simulate(SILICON::simulation::Simulator& sim) override;
  void serializeYosys(SILICON::yosys::SerializationContext& context) const override;
};

class Decoder : public Component {
public:
  [[nodiscard]] std::vector<PortDescription> portDescriptions() const override;

  static constexpr std::string_view Type = "Decoder";

  enum class Inputs : unsigned int {
    Enable    = 0,
    Selection = 1,
  };

  enum class Outputs : unsigned int {
    Out = 0,
  };

  std::string_view  typeName() const override { return Type; }
  ComponentMetadata metadata() const override
  {
    return {.displayName = "Decoder",
            .description =
                "Drives one output high from a binary selection bus when enabled.",
            .category                = ComponentCategory::Multiplexers,
            .configurationProperties = {"selectionSize"}};
  }

  Decoder();
  Decoder(Bus enable, Bus selection, Bus output);

  int setSelectionSize(int selectionSize);

  void simulate(SILICON::simulation::Simulator& sim) override;
  void serializeYosys(SILICON::yosys::SerializationContext& context) const override;
};

}  // namespace SILICON::extra
