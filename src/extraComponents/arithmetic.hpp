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
#include <string>
#include <string_view>

#include <core/component.hpp>
#include <core/wire.hpp>

namespace SILICON::extra {
using namespace SILICON::core;

/**
 * @class Extender
 * @brief Changes a bus width using signed or unsigned extension.
 */
class Extender : public Component {
public:
  [[nodiscard]] std::vector<PortDescription> portDescriptions() const override;
  [[nodiscard]] std::vector<DocumentationConfiguration>
  documentationConfigurations() const override;

  static constexpr std::string_view Type          = "Extender";
  static constexpr std::string_view SIGNED_MODE   = "signed";
  static constexpr std::string_view UNSIGNED_MODE = "unsigned";

  std::string_view  typeName() const override { return Type; }
  ComponentMetadata metadata() const override
  {
    return {.displayName = "Extender",
            .description = "Changes a bus width using signed or unsigned extension.",
            .category    = ComponentCategory::Arithmetic,
            .configurationProperties = {"inSize", "outSize", "mode"}};
  }

  Extender();
  Extender(Bus in, Bus out, std::string mode = std::string(UNSIGNED_MODE));

  int setInputSize(int width);
  int setOutputSize(int width);

  void simulate(SILICON::simulation::Simulator& sim) override;
  void serializeYosys(SILICON::yosys::SerializationContext& context) const override;
};

/**
 * @class Complementer
 * @brief Gives the two's complement of a number
 */
class Complementer : public Component {
public:
  [[nodiscard]] std::vector<PortDescription> portDescriptions() const override;

  static constexpr std::string_view Type = "Complementer";

  std::string_view  typeName() const override { return Type; }
  ComponentMetadata metadata() const override
  {
    return {.displayName             = "Two's complement",
            .description             = "Gives the two's complement of a binary number",
            .category                = ComponentCategory::Arithmetic,
            .configurationProperties = {"size"}};
  }

  Complementer();
  Complementer(Bus in, Bus out);
  int setSize(int width);

  void simulate(SILICON::simulation::Simulator& sim) override;
  void serializeYosys(SILICON::yosys::SerializationContext& context) const override;
};

/**
 * @class HalfAdder
 * @brief One-bit half adder.
 *
 * Computes Sum = A xor B and Cout = A and B after the configured delay.
 * Input order: A, B. Output order: Sum, Cout.
 */
class HalfAdder : public Component {
public:
  [[nodiscard]] std::vector<PortDescription> portDescriptions() const override;

  /** @brief Serialization/type-registry identifier. */
  static constexpr std::string_view Type = "HalfAdder";

  /**
   * @brief Returns the component type name.
   * @return Type identifier
   */
  std::string_view  typeName() const override { return Type; }
  ComponentMetadata metadata() const override
  {
    return {.displayName = "Half Adder",
            .description = "Adds two one-bit inputs and outputs sum and carry.",
            .category    = ComponentCategory::Arithmetic};
  }

  /** @brief Input bus indices for HalfAdder. */
  enum class Inputs : unsigned int {
    /** @brief First addend bit. */
    A = 0,
    /** @brief Second addend bit. */
    B = 1,
  };

  /** @brief Output bus indices for HalfAdder. */
  enum class Outputs : unsigned int {
    /** @brief Sum bit. */
    Sum = 0,
    /** @brief Carry-out bit. */
    Cout = 1,
  };

  /** @brief Constructs an unconnected half adder. */
  HalfAdder();

  /**
   * @brief Constructs a connected half adder.
   * @param inputs Input wires ordered as A and B
   * @param sum Sum output
   * @param cout Carry-out output
   */
  HalfAdder(std::array<Wire_ptr, 2> inputs, Wire_ptr sum, Wire_ptr cout);

  /**
   * @brief Evaluates the half-adder truth table.
   * @param sim SILICON::simulation::Simulator used to drive output wires
   */
  void simulate(SILICON::simulation::Simulator& sim) override;
  void serializeYosys(SILICON::yosys::SerializationContext& context) const override;
};

/**
 * @class FullAdder
 * @brief One-bit full adder.
 *
 * Computes a one-bit sum and carry from A, B, and Cin after the configured delay.
 * Input order: A, B, Cin. Output order: Sum, Cout.
 */
class FullAdder : public Component {
public:
  [[nodiscard]] std::vector<PortDescription> portDescriptions() const override;

  /** @brief Serialization/type-registry identifier. */
  static constexpr std::string_view Type = "FullAdder";

  /**
   * @brief Returns the component type name.
   * @return Type identifier
   */
  std::string_view  typeName() const override { return Type; }
  ComponentMetadata metadata() const override
  {
    return {.displayName = "Full Adder",
            .description =
                "Adds two one-bit inputs plus carry-in and outputs sum and carry.",
            .category = ComponentCategory::Arithmetic};
  }

  /** @brief Input bus indices for FullAdder. */
  enum class Inputs : unsigned int {
    /** @brief First addend bit. */
    A = 0,
    /** @brief Second addend bit. */
    B = 1,
    /** @brief Carry-in bit. */
    Cin = 2,
  };

  /** @brief Output bus indices for FullAdder. */
  enum class Outputs : unsigned int {
    /** @brief Sum bit. */
    Sum = 0,
    /** @brief Carry-out bit. */
    Cout = 1,
  };

  /** @brief Constructs an unconnected full adder. */
  FullAdder();

  /**
   * @brief Constructs a connected full adder.
   * @param inputs Input wires ordered as A and B
   * @param cin Carry-in input
   * @param sum Sum output
   * @param cout Carry-out output
   */
  FullAdder(std::array<Wire_ptr, 2> inputs, Wire_ptr cin, Wire_ptr sum, Wire_ptr cout);

  /**
   * @brief Evaluates the full-adder truth table.
   * @param sim SILICON::simulation::Simulator used to drive output wires
   */
  void simulate(SILICON::simulation::Simulator& sim) override;
  void serializeYosys(SILICON::yosys::SerializationContext& context) const override;
};

/**
 * @class AdderNBits
 * @brief Fixed-width unsigned ripple adder.
 *
 * Adds two equally sized input buses, drives a same-width sum bus, and emits a
 * one-bit carry-out after the configured delay.
 * Input order: A, B. Output order: Sum, Cout.
 */
class AdderNBits : public Component {
public:
  [[nodiscard]] std::vector<PortDescription> portDescriptions() const override;

  /** @brief Serialization/type-registry identifier. */
  static constexpr std::string_view Type = "AdderNBits";

  /**
   * @brief Returns the component type name.
   * @return Type identifier
   */
  std::string_view  typeName() const override { return Type; }
  ComponentMetadata metadata() const override
  {
    return {.displayName = "N-bit Adder",
            .description = "Adds two fixed-width buses and outputs sum and carry.",
            .category    = ComponentCategory::Arithmetic,
            .configurationProperties = {"size"}};
  }

  /** @brief Input bus indices for AdderNBits. */
  enum class Inputs : unsigned int {
    /** @brief First addend bus, least-significant bit first. */
    A = 0,
    /** @brief Second addend bus, least-significant bit first. */
    B = 1,
  };

  /** @brief Output bus indices for AdderNBits. */
  enum class Outputs : unsigned int {
    /** @brief Sum bus, least-significant bit first. */
    Sum = 0,
    /** @brief Carry-out bit. */
    Cout = 1,
  };

  /** @brief Constructs an unconnected N-bit adder. */
  AdderNBits();

  /**
   * @brief Constructs a connected N-bit adder.
   * @param inputs Input buses ordered as A and B
   * @param sum Sum output bus
   * @param cout Carry-out output
   */
  AdderNBits(std::array<Bus, 2> inputs, Bus sum, Wire_ptr cout);

  /**
   * @brief Evaluates the N-bit adder.
   * @param sim SILICON::simulation::Simulator used to drive output wires
   */
  void simulate(SILICON::simulation::Simulator& sim) override;
  void serializeYosys(SILICON::yosys::SerializationContext& context) const override;

  /**
   * @brief Resizes both inputs, the sum output, and the carry output.
   * @param width New adder width in bits
   * @return Applied width, or the current configured size when width is invalid
   */
  int setSize(int width);
};

/** Shifts a value by an unsigned amount, preserving its width. */
class Shifter : public Component {
public:
  [[nodiscard]] std::vector<PortDescription> portDescriptions() const override;

  static constexpr std::string_view Type       = "Shifter";
  static constexpr std::string_view LEFT_MODE  = "left";
  static constexpr std::string_view RIGHT_MODE = "right";

  enum class Inputs : unsigned int { Value = 0, Amount = 1 };
  enum class Outputs : unsigned int { Result = 0 };

  std::string_view  typeName() const override { return Type; }
  ComponentMetadata metadata() const override
  {
    return {.displayName             = "Shifter",
            .description             = "Shifts a bus left or right by a variable amount.",
            .category                = ComponentCategory::Arithmetic,
            .configurationProperties = {"size", "amountSize", "mode", "signed"}};
  }

  Shifter();
  Shifter(Bus value, Bus amount, Bus result);

  int  setSize(int width);
  int  setAmountSize(int width);
  void simulate(SILICON::simulation::Simulator& sim) override;
  void serializeYosys(SILICON::yosys::SerializationContext& context) const override;
};

/** Fixed-width product, retaining the least-significant size bits. */
class Multiplier : public Component {
public:
  [[nodiscard]] std::vector<PortDescription> portDescriptions() const override;

  static constexpr std::string_view Type = "Multiplier";
  enum class Inputs : unsigned int { A = 0, B = 1 };
  enum class Outputs : unsigned int { Product = 0 };

  std::string_view  typeName() const override { return Type; }
  ComponentMetadata metadata() const override
  {
    return {.displayName = "Multiplier",
            .description = "Multiplies two fixed-width signed or unsigned buses.",
            .category    = ComponentCategory::Arithmetic,
            .configurationProperties = {"size", "signed"}};
  }

  Multiplier();
  Multiplier(std::array<Bus, 2> inputs, Bus product);
  int  setSize(int width);
  void simulate(SILICON::simulation::Simulator& sim) override;
  void serializeYosys(SILICON::yosys::SerializationContext& context) const override;
};

/** Fixed-width division, truncating toward zero. Remainder follows the dividend's sign.
 * Division by zero drives UNKNOWN on both outputs.
 */
class Divider : public Component {
public:
  [[nodiscard]] std::vector<PortDescription> portDescriptions() const override;

  static constexpr std::string_view Type = "Divider";
  enum class Inputs : unsigned int { A = 0, B = 1 };
  enum class Outputs : unsigned int { Div = 0, Mod = 1 };

  std::string_view  typeName() const override { return Type; }
  ComponentMetadata metadata() const override
  {
    return {.displayName = "Divider",
            .description =
                "Divides two fixed-width buses and outputs quotient and remainder.",
            .category                = ComponentCategory::Arithmetic,
            .configurationProperties = {"size", "signed"}};
  }

  Divider();
  Divider(std::array<Bus, 2> inputs, Bus quotient, Bus remainder);
  int  setSize(int width);
  void simulate(SILICON::simulation::Simulator& sim) override;
  void serializeYosys(SILICON::yosys::SerializationContext& context) const override;
};

class Comparator : public Component {
public:
  [[nodiscard]] std::vector<PortDescription> portDescriptions() const override;

  static constexpr std::string_view Type = "Comparator";

  std::string_view  typeName() const override { return Type; }
  ComponentMetadata metadata() const override
  {
    return {.displayName = "Comparator",
            .description = "Returns the result of a comparison between two values",
            .category    = ComponentCategory::Arithmetic,
            .configurationProperties = {"size", "mode", "signed"}};
  }

  Comparator();
  Comparator(std::array<Bus, 2> inputBuses, Wire_ptr output);

  void simulate(SILICON::simulation::Simulator& sim) override;
  void serializeYosys(SILICON::yosys::SerializationContext& context) const override;

  int         setSize(int width);
  std::string setMode(std::string mode);

private:
  uint64_t propagationDelay = 0;
};

}  // namespace SILICON::extra
