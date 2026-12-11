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
#include <array>
#include <memory>
#include <utility>

#include <core/component.hpp>
#include <core/wire.hpp>

namespace SILICON::core {

/**
 * @brief Base class for combinational logic gates.
 *
 * All gates expose `delay` and `size` properties. Multi-input gates additionally
 * expose `bitwise`: when enabled, every input and the single output are resized to
 * `size` bits and the gate logic is applied independently on each bit. `NotGate`
 * is inherently bitwise whenever its size is greater than one. In non-bitwise
 * mode with size greater than one, a single input bus is reduced to a scalar
 * output, as if each bit were a separate one-bit input.
 */
class Gate : public Component {
private:
  void                      initializeProperties(bool enableBitwiseProperties);
  void                      configureIO(int size, bool bitwise);
  [[nodiscard]] std::size_t configuredInputCount(int width, bool bitwise) const;
  static unsigned int       configuredOutputWidth(unsigned int width, bool bitwise);
  std::size_t               scalarInputCount = 2;

public:
  [[nodiscard]] std::vector<PortDescription> portDescriptions() const override;
  [[nodiscard]] std::vector<DocumentationConfiguration>
  documentationConfigurations() const override;

  /**
   * @brief Constructs a gate with scalar I/O and bitwise properties enabled.
   * @param inputs Input wires, one per input port
   * @param output Output wire
   */
  Gate(const std::vector<Wire_ptr>& inputs, Wire_ptr output);

  /**
   * @brief Constructs an empty gate instance for factory/serialization usage.
   */
  Gate();

protected:
  /**
   * @brief Constructs an empty gate and optionally enables bitwise properties.
   * @param enableBitwiseProperties Whether to expose configurable bitwise properties
   */
  explicit Gate(bool enableBitwiseProperties);

  /**
   * @brief Constructs a gate with I/O and optional bitwise property support.
   * @param inputs Input wires, one per input port
   * @param output Output wire
   * @param enableBitwiseProperties Whether to expose configurable bitwise properties
   */
  Gate(const std::vector<Wire_ptr>& inputs, Wire_ptr output,
       bool enableBitwiseProperties);

  /**
   * @brief Resizes every input bus and the output bus to the same width.
   * @param width New bus width to apply consistently across the gate I/O
   */
  int setSize(int width);
};

class AndGate : public Gate {
public:
  static constexpr std::string_view Type = "AndGate";
  std::string_view                  typeName() const override { return Type; }
  ComponentMetadata                 metadata() const override
  {
    return {.displayName             = "AND Gate",
            .description             = "Outputs HIGH only when every input is HIGH.",
            .category                = ComponentCategory::Gates,
            .configurationProperties = {"size", "bitwise"}};
  }

  AndGate() = default;
  AndGate(const std::vector<Wire_ptr>& inputs, Wire_ptr output);
  void simulate(SILICON::simulation::Simulator& sim) override;
  void serializeYosys(SILICON::yosys::SerializationContext& context) const override;
};

class OrGate : public Gate {
public:
  static constexpr std::string_view Type = "OrGate";
  std::string_view                  typeName() const override { return Type; }
  ComponentMetadata                 metadata() const override
  {
    return {.displayName             = "OR Gate",
            .description             = "Outputs HIGH when at least one input is HIGH.",
            .category                = ComponentCategory::Gates,
            .configurationProperties = {"size", "bitwise"}};
  }

  OrGate() = default;
  OrGate(const std::vector<Wire_ptr>& inputs, Wire_ptr output);
  void simulate(SILICON::simulation::Simulator& sim) override;
  void serializeYosys(SILICON::yosys::SerializationContext& context) const override;
};

class NotGate : public Gate {
private:
  void initializeNotProperties();

public:
  static constexpr std::string_view Type = "NotGate";
  std::string_view                  typeName() const override { return Type; }
  ComponentMetadata                 metadata() const override
  {
    return {.displayName             = "NOT Gate",
            .description             = "Inverts an input signal or bus.",
            .category                = ComponentCategory::Gates,
            .configurationProperties = {"size"}};
  }

  NotGate();
  NotGate(Wire_ptr input, Wire_ptr output);
  void simulate(SILICON::simulation::Simulator& sim) override;
  void serializeYosys(SILICON::yosys::SerializationContext& context) const override;
};

class TriBuffer : public Gate {
private:
  void initializeTriBufferProperties();

public:
  static constexpr std::string_view Type = "TriBuffer";
  std::string_view                  typeName() const override { return Type; }
  ComponentMetadata                 metadata() const override
  {
    return {.displayName = "Tri-State Buffer",
            .description = "Passes the input while enabled; otherwise releases the "
                           "output to high impedance.",
            .category    = ComponentCategory::Gates,
            .configurationProperties = {"size"}};
  }

  TriBuffer();
  TriBuffer(Wire_ptr input, Wire_ptr enable, Wire_ptr output);
  [[nodiscard]] std::vector<PortDescription> portDescriptions() const override;
  [[nodiscard]] std::vector<DocumentationConfiguration>
       documentationConfigurations() const override;
  void simulate(SILICON::simulation::Simulator& sim) override;
  void serializeYosys(SILICON::yosys::SerializationContext& context) const override;
};

class NandGate : public Gate {
public:
  static constexpr std::string_view Type = "NandGate";
  std::string_view                  typeName() const override { return Type; }
  ComponentMetadata                 metadata() const override
  {
    return {.displayName             = "NAND Gate",
            .description             = "Outputs the inverse of an AND operation.",
            .category                = ComponentCategory::Gates,
            .configurationProperties = {"size", "bitwise"}};
  }

  NandGate() = default;
  NandGate(const std::vector<Wire_ptr>& inputs, Wire_ptr output);
  void simulate(SILICON::simulation::Simulator& sim) override;
  void serializeYosys(SILICON::yosys::SerializationContext& context) const override;
};

class NorGate : public Gate {
public:
  static constexpr std::string_view Type = "NorGate";
  std::string_view                  typeName() const override { return Type; }
  ComponentMetadata                 metadata() const override
  {
    return {.displayName             = "NOR Gate",
            .description             = "Outputs the inverse of an OR operation.",
            .category                = ComponentCategory::Gates,
            .configurationProperties = {"size", "bitwise"}};
  }

  NorGate() = default;
  NorGate(const std::vector<Wire_ptr>& inputs, Wire_ptr output);
  void simulate(SILICON::simulation::Simulator& sim) override;
  void serializeYosys(SILICON::yosys::SerializationContext& context) const override;
};

class XorGate : public Gate {
public:
  static constexpr std::string_view Type = "XorGate";
  std::string_view                  typeName() const override { return Type; }
  ComponentMetadata                 metadata() const override
  {
    return {.displayName = "XOR Gate",
            .description =
                "Outputs HIGH for odd parity of input signals or reduced input bits.",
            .category                = ComponentCategory::Gates,
            .configurationProperties = {"size", "bitwise"}};
  }

  XorGate() = default;
  XorGate(const std::array<Wire_ptr, 2>& inputs, Wire_ptr output);
  void simulate(SILICON::simulation::Simulator& sim) override;
  void serializeYosys(SILICON::yosys::SerializationContext& context) const override;
};

}  // namespace SILICON::core
