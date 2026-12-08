#include "yosys_test_helpers.hpp"

namespace {
using SILICON::yosys::Json;
using SILICON::yosys::SerializationContext;

Json expression(const std::string& type, int aWidth, int bWidth, int yWidth,
                bool aSigned = false, bool bSigned = false)
{
  int  next = 2;
  Json a    = signalBits(next, aWidth);
  Json b    = signalBits(next, bWidth);
  Json y    = signalBits(next, yWidth);
  Json parameters{{"A_SIGNED", SerializationContext::parameter(aSigned, 1)},
                  {"A_WIDTH", SerializationContext::parameter(aWidth)},
                  {"Y_WIDTH", SerializationContext::parameter(yWidth)}};
  Json connections{{"A", a}, {"Y", y}};
  if (type != "$logic_not") {
    parameters["B_SIGNED"] = SerializationContext::parameter(bSigned, 1);
    parameters["B_WIDTH"]  = SerializationContext::parameter(bWidth);
    connections["B"]       = b;
  }
  return Json{{"modules",
               {{"top",
                 {{"ports", Json::object()},
                  {"cells",
                   {{"op",
                     {{"type", type},
                      {"parameters", parameters},
                      {"connections", connections}}}}}}}}}};
}
}  // namespace

#ifdef SILICON_TEST_YOSYS_PLUGIN_AVAILABLE
namespace {
const Json& operation(const Json& design)
{
  return design.at("modules").at("top").at("cells").at("op");
}
int parameter(const Json& cell, const char* name)
{
  return std::stoi(cell.at("parameters").at(name).get<std::string>(), nullptr, 2);
}
}  // namespace

TEST(YosysLegalizationTest, LogicalPassPreservesWholeOperandTruthAndNarrowsResults)
{
  for (const auto& [type, mode] : std::array<std::pair<const char*, int>, 3>{
           {{"$logic_and", 0}, {"$logic_or", 1}, {"$logic_not", 2}}}) {
    for (int width : {1, 4}) {
      auto        source = expression(type, width, 3, 3);
      const auto first = Json::parse(legalizeExpressions(source.dump(), "silicon_logic"));
      const auto& cell = operation(first);
      EXPECT_EQ(cell.at("type"), "SILICON_LOGIC");
      EXPECT_EQ(parameter(cell, "MODE"), mode);
      EXPECT_EQ(parameter(cell, "A_WIDTH"), width);
      EXPECT_EQ(cell.at("connections").at("A").size(), width);
      EXPECT_EQ(cell.at("connections").at("Y").size(), 1);
      EXPECT_EQ(
          operation(Json::parse(legalizeExpressions(first.dump(), "silicon_logic"))),
          cell);
      EXPECT_NO_THROW((void)SILICON::yosys::deserialize(first.dump()));
    }
  }
}

TEST(YosysLegalizationTest, ComparisonPassNormalizesWidthsModesAndSignedness)
{
  for (const auto& [type, mode] : std::array<std::pair<const char*, int>, 5>{
           {{"$eq", 0}, {"$lt", 1}, {"$le", 2}, {"$gt", 3}, {"$ge", 4}}}) {
    for (const auto& [aSigned, bSigned] :
         {std::pair{false, false}, std::pair{true, true}, std::pair{true, false}}) {
      const auto  first = Json::parse(legalizeExpressions(
          expression(type, 3, 5, 3, aSigned, bSigned).dump(), "silicon_compare"));
      const auto& cell  = operation(first);
      EXPECT_EQ(cell.at("type"), "SILICON_COMPARE");
      EXPECT_EQ(parameter(cell, "WIDTH"), 5);
      EXPECT_EQ(parameter(cell, "MODE"), mode);
      EXPECT_EQ(parameter(cell, "SIGNED"), aSigned && bSigned);
      EXPECT_EQ(cell.at("connections").at("A").size(), 5);
      EXPECT_EQ(cell.at("connections").at("B").size(), 5);
      EXPECT_EQ(cell.at("connections").at("Y").size(), 1);
      EXPECT_EQ(cell.at("connections").at("A").at(3),
                aSigned && bSigned ? cell.at("connections").at("A").at(2) : Json("0"));
      EXPECT_EQ(
          operation(Json::parse(legalizeExpressions(first.dump(), "silicon_compare"))),
          cell);
      EXPECT_NO_THROW((void)SILICON::yosys::deserialize(first.dump()));
    }
  }
}

TEST(YosysLegalizationTest, InequalityPassInvertsEqualityAndIsIdempotent)
{
  const auto  source = comparisonDesign("$ne", 3, 5, 3, true, true);
  const auto  first  = Json::parse(legalizeExpressions(source.dump(), "silicon_compare"));
  const auto& module = first.at("modules").at("top");
  const auto& cells  = module.at("cells");
  ASSERT_EQ(cells.size(), 2);
  const auto& compare = cells.at("compare");
  EXPECT_EQ(compare.at("type"), "SILICON_COMPARE");
  EXPECT_EQ(parameter(compare, "MODE"), 0);
  EXPECT_EQ(parameter(compare, "WIDTH"), 5);
  EXPECT_EQ(parameter(compare, "SIGNED"), 1);
  for (const auto& cell : cells) {
    if (cell.at("type") != "$not")
      continue;
    EXPECT_EQ(cell.at("connections").at("A"), compare.at("connections").at("Y"));
    EXPECT_EQ(cell.at("connections").at("Y").at(0),
              module.at("ports").at("y").at("bits").at(0));
  }
  EXPECT_EQ(module.at("ports").at("y").at("bits").at(1), "0");
  EXPECT_EQ(module.at("ports").at("y").at("bits").at(2), "0");
  const auto second = Json::parse(legalizeExpressions(first.dump(), "silicon_compare"));
  EXPECT_EQ(second.at("modules"), first.at("modules"));
  EXPECT_NO_THROW((void)SILICON::yosys::deserialize(first.dump()));
}

TEST(YosysLegalizationTest, ShiftPassNormalizesWidthDirectionAndArithmeticMode)
{
  for (const auto& [type, direction] : std::array<std::pair<const char*, int>, 3>{
           {{"$shl", 0}, {"$shr", 1}, {"$sshr", 1}}}) {
    for (bool sign : {false, true}) {
      for (const auto& [aWidth, yWidth] : {std::pair{3, 5}, std::pair{5, 3}}) {
        const auto  first = Json::parse(legalizeExpressions(
            expression(type, aWidth, 2, yWidth, sign).dump(), "silicon_shift"));
        const auto& cell  = operation(first);
        EXPECT_EQ(cell.at("type"), "SILICON_SHIFT");
        EXPECT_EQ(parameter(cell, "WIDTH"), yWidth);
        EXPECT_EQ(parameter(cell, "DIRECTION"), direction);
        EXPECT_EQ(parameter(cell, "ARITHMETIC"), type == std::string("$sshr") && sign);
        EXPECT_EQ(cell.at("connections").at("A").size(), yWidth);
        EXPECT_EQ(cell.at("connections").at("B").size(), 2);
        EXPECT_EQ(
            operation(Json::parse(legalizeExpressions(first.dump(), "silicon_shift"))),
            cell);
        EXPECT_NO_THROW((void)SILICON::yosys::deserialize(first.dump()));
      }
    }
  }
  EXPECT_THROW((void)legalizeExpressions(expression("$shr", 3, 2, 3, false, true).dump(),
                                         "silicon_shift"),
               std::runtime_error);
}

TEST(YosysLegalizationTest, FinalValidationRejectsUnsupportedCell)
{
  EXPECT_THROW(
      (void)legalizeExpressions(expression("$pow", 3, 3, 3).dump(), "silicon_validate"),
      std::runtime_error);
}

TEST(YosysLegalizationTest, DynamicSelectionsPreserveSignedOffsetsAndUnknownPadding)
{
  const auto passes = std::format("silicon_legalize \"{}/silicon_techmap.v\"",
                                  SILICON_TEST_YOSYS_RESOURCE_DIR);
  for (int aWidth : {1, 3, 5}) {
    for (int yWidth : {1, 2, 7}) {
      for (int bWidth : {1, 5, 32}) {
        for (bool sign : {false, true}) {
          SCOPED_TRACE(std::format("aWidth={} yWidth={} bWidth={} signed={}", aWidth,
                                   yWidth, bWidth, sign));
          auto design = subtractionDesign(aWidth, bWidth, yWidth, false, sign);
          onlyModule(design)["cells"].begin().value()["type"] = "$shiftx";
          const auto legalized = legalizeExpressions(design.dump(), passes);
          const auto circuit =
              std::make_shared<Circuit>(SILICON::yosys::deserialize(legalized));
          const auto inputA = findNamedComponent<Component>(*circuit, "a");
          const auto inputB = findNamedComponent<Component>(*circuit, "b");
          const auto output = findNamedComponent<Component>(*circuit, "y");
          ASSERT_TRUE(inputA);
          ASSERT_TRUE(inputB);
          ASSERT_TRUE(output);
          Simulator simulator(circuit);
          for (unsigned a : {0u, 1u, 5u, 31u}) {
            for (unsigned rawB : {0u, 1u, 2u, 3u, 4u, 7u, 15u, 16u, 17u, 30u, 31u,
                                  0x80000000u, 0xffffffffu}) {
              const auto         b = rawB & ((std::uint64_t{1} << bWidth) - 1);
              const std::int64_t offset =
                  sign && (b & (std::uint64_t{1} << (bWidth - 1)))
                      ? static_cast<std::int64_t>(b) - (std::int64_t{1} << bWidth)
                      : static_cast<std::int64_t>(b);
              BusValue expected(yWidth, State::UNKNOWN);
              for (int bit = 0; bit < yWidth; ++bit) {
                const auto index = offset + bit;
                if (index >= 0 && index < aWidth)
                  expected[bit] = (a & (1u << index)) ? State::HIGH : State::LOW;
              }
              SCOPED_TRACE(std::format("a={} offset={}", a, offset));
              ASSERT_EQ(
                  simulator.setBus(inputA->outputBuses()[0], valueFor(aWidth, a), inputA),
                  Simulator::RunResult::Completed);
              ASSERT_EQ(
                  simulator.setBus(inputB->outputBuses()[0], valueFor(bWidth, b), inputB),
                  Simulator::RunResult::Completed);
              ASSERT_EQ(simulator.runUntilIdle(), Simulator::RunResult::Completed);
              EXPECT_EQ(output->inputBuses()[0].getCurrentValue(), expected);
            }
          }
          EXPECT_EQ(
              Json::parse(legalizeExpressions(legalized, "silicon_shift")).at("modules"),
              Json::parse(legalized).at("modules"));
        }
      }
    }
  }
}

TEST(YosysLegalizationTest, ZeroMinusOperandLowersToNegWithSubtractionSignedness)
{
  for (bool aSigned : {false, true}) {
    for (bool bSigned : {false, true}) {
      for (int resultWidth : {2, 3, 6}) {
        SCOPED_TRACE(std::format("aSigned={} bSigned={} resultWidth={}", aSigned, bSigned,
                                 resultWidth));
        auto  source     = subtractionDesign(5, 3, resultWidth, aSigned, bSigned);
        auto& sourceCell = onlyModule(source)["cells"].begin().value();
        sourceCell["connections"]["A"] = Json::array({"0", "0", "0", "0", "0"});
        const auto passes = std::format("techmap -map \"{}/silicon_techmap.v\"\n"
                                        "silicon_validate",
                                        SILICON_TEST_YOSYS_RESOURCE_DIR);
        const auto mapped = Json::parse(legalizeExpressions(source.dump(), passes));
        const auto cell   = onlyCell(mapped);
        ASSERT_EQ(cell.at("type"), "$neg");
        EXPECT_EQ(parameter(cell, "A_SIGNED"), aSigned && bSigned);
        EXPECT_EQ(parameter(cell, "A_WIDTH"), 3);
        EXPECT_EQ(parameter(cell, "Y_WIDTH"), resultWidth);
        EXPECT_EQ(cell.at("connections").at("A"), sourceCell.at("connections").at("B"));
        EXPECT_EQ(Json::parse(legalizeExpressions(mapped.dump(), passes)).at("modules"),
                  mapped.at("modules"));

        const auto circuit =
            std::make_shared<Circuit>(SILICON::yosys::deserialize(mapped.dump()));
        EXPECT_EQ(componentTypes(*circuit).count("Complementer"), 1);
        EXPECT_EQ(componentTypes(*circuit).count("AdderNBits"), 0);
        for (unsigned int b = 0; b < 8; ++b) {
          const int operand = aSigned && bSigned && (b & 4u) ? static_cast<int>(b) - 8
                                                             : static_cast<int>(b);
          EXPECT_EQ(evaluateBinaryCircuit(circuit, 0, b),
                    valueFor(resultWidth, static_cast<unsigned int>(-operand)
                                              & ((1u << resultWidth) - 1)));
        }
      }
    }
  }
}

TEST(YosysLegalizationTest, SubtractionWithNonzeroOrUnknownMinuendStaysSub)
{
  for (const auto& bits : {Json::array({"1", "0", "0"}), Json::array({"x", "0", "0"}),
                           Json::array({2, "0", "0"})}) {
    auto source = subtractionDesign(3, 3, 3, false, false);
    onlyModule(source)["cells"].begin().value()["connections"]["A"] = bits;
    const auto mapped = Json::parse(legalizeExpressions(
        source.dump(), std::format("techmap -map \"{}/silicon_techmap.v\"",
                                   SILICON_TEST_YOSYS_RESOURCE_DIR)));
    EXPECT_EQ(onlyCell(mapped).at("type"), "$sub");
  }
}
#endif

TEST(YosysLegalizationEndToEndTest, ImportsComparisonsAndShiftsFromVerilog)
{
#ifdef SILICON_TEST_YOSYS_PLUGIN_AVAILABLE
  struct Case {
    const char* expression;
    const char* component;
    int         a;
    int         b;
    int         y;
    int         width;
  };
  const std::array cases{
      Case{"a == b", "Comparator", 2, 2, 1, 1},
      Case{"a < b", "Comparator", 2, 3, 1, 1},
      Case{"a <= b", "Comparator", 2, 3, 1, 1},
      Case{"a > b", "Comparator", 3, 2, 1, 1},
      Case{"a >= b", "Comparator", 3, 2, 1, 1},
      Case{"a << b", "Shifter", 6, 1, 4, 3},
      Case{"a >> b", "Shifter", 6, 1, 3, 3},
      Case{"$signed(a) >>> b", "Shifter", 6, 1, 7, 3},
  };
  for (const auto& item : cases) {
    SCOPED_TRACE(item.expression);
    const auto source  = std::format("module top(input [2:0] a, input [2:0] b, output "
                                      "[{}:0] y); assign y = {}; endmodule",
                                     item.width - 1, item.expression);
    const auto circuit = std::make_shared<Circuit>(importVerilog(source, "top"));
    EXPECT_EQ(componentTypes(*circuit).count(item.component), 1);
    EXPECT_EQ(evaluateBinaryCircuit(circuit, item.a, item.b),
              valueFor(item.width, item.y));
  }
#else
  GTEST_SKIP() << "The SILICON Yosys plugin is unavailable";
#endif
}

TEST(YosysLegalizationEndToEndTest, ImportsInequalityWithMixedWidthsAndSignedness)
{
#ifdef SILICON_TEST_YOSYS_PLUGIN_AVAILABLE
  for (const auto& [aSigned, bSigned] :
       {std::pair{false, false}, std::pair{true, true}, std::pair{true, false},
        std::pair{false, true}}) {
    for (int resultWidth : {1, 4}) {
      SCOPED_TRACE(std::format("aSigned={} bSigned={} resultWidth={}", aSigned, bSigned,
                               resultWidth));
      const auto source =
          std::format("module top(input {} [2:0] a, input {} [4:0] b, output [{}:0] y); "
                      "assign y = a != b; endmodule",
                      aSigned ? "signed" : "", bSigned ? "signed" : "", resultWidth - 1);
      const auto circuit = std::make_shared<Circuit>(importVerilog(source, "top"));
      EXPECT_EQ(componentTypes(*circuit).count("Comparator"), 1);
      EXPECT_EQ(componentTypes(*circuit).count("NotGate"), 1);
      for (unsigned int a : {0u, 1u, 4u, 7u}) {
        for (unsigned int b : {0u, 1u, 4u, 7u, 28u, 31u}) {
          SCOPED_TRACE(std::format("a={} b={}", a, b));
          const auto extendedA = aSigned && bSigned && (a & 4u) ? a | 24u : a;
          EXPECT_EQ(evaluateBinaryCircuit(circuit, a, b),
                    valueFor(resultWidth, extendedA != b));
        }
      }
    }
  }
#else
  GTEST_SKIP() << "The SILICON Yosys plugin is unavailable";
#endif
}

TEST(YosysLegalizationEndToEndTest, ImportsVectorConditionsUsingWholeOperandTruth)
{
#ifdef SILICON_TEST_YOSYS_PLUGIN_AVAILABLE
  for (int width : {2, 3, 8}) {
    for (bool sign : {false, true}) {
      SCOPED_TRACE(std::format("width={} signed={}", width, sign));
      const auto source =
          std::format("module top(input {} [{}:0] a, input [3:0] b, output [3:0] y); "
                      "assign y = a ? b : 4'h9; endmodule",
                      sign ? "signed" : "", width - 1);
      const auto circuit = std::make_shared<Circuit>(importVerilog(source, "top"));
      EXPECT_GT(componentTypes(*circuit).count("OrGate"), 0);
      for (unsigned int a = 0; a < (1u << width); ++a) {
        for (unsigned int b : {0u, 5u, 15u}) {
          SCOPED_TRACE(std::format("a={} b={}", a, b));
          EXPECT_EQ(evaluateBinaryCircuit(circuit, a, b), valueFor(4, a ? b : 9));
        }
      }
    }
  }
#else
  GTEST_SKIP() << "The SILICON Yosys plugin is unavailable";
#endif
}

TEST(YosysLegalizationEndToEndTest, ImportsNegationAsTwosComplementWithWidthConversion)
{
#ifdef SILICON_TEST_YOSYS_PLUGIN_AVAILABLE
  for (bool sign : {false, true}) {
    for (int resultWidth : {2, 3, 5}) {
      SCOPED_TRACE(std::format("signed={} resultWidth={}", sign, resultWidth));
      const auto source = std::format(
          "module top(input {} [2:0] a, output [{}:0] y); assign y = -a; endmodule",
          sign ? "signed" : "", resultWidth - 1);
      const auto circuit = std::make_shared<Circuit>(importVerilog(source, "top"));
      EXPECT_EQ(componentTypes(*circuit).count("Complementer"), 1);
      EXPECT_EQ(componentTypes(*circuit).count("AdderNBits"), 0);
      const auto input  = findNamedComponent<DummyBusInputComponent>(*circuit, "a");
      const auto output = findNamedComponent<DummyBusOutputComponent>(*circuit, "y");
      ASSERT_TRUE(input);
      ASSERT_TRUE(output);
      for (unsigned int a = 0; a < 8; ++a) {
        SCOPED_TRACE(std::format("a={}", a));
        input->setBusValue(valueFor(3, a));
        Simulator simulator(circuit);
        ASSERT_EQ(simulator.runUntilIdle(), Simulator::RunResult::Completed);
        const int operand =
            sign && (a & 4u) ? static_cast<int>(a) - 8 : static_cast<int>(a);
        const auto expected =
            static_cast<unsigned int>(-operand) & ((1u << resultWidth) - 1);
        EXPECT_EQ(output->inputBuses()[0].getCurrentValue(),
                  valueFor(resultWidth, expected));
      }
    }
  }
#else
  GTEST_SKIP() << "The SILICON Yosys plugin is unavailable";
#endif
}

TEST(YosysCanonicalImporterTest, ImportsCanonicalExpressionCellsWithoutYosys)
{
  using SILICON::yosys::Json;
  using SILICON::yosys::SerializationContext;
  struct Case {
    const char* type;
    Json        parameters;
    const char* component;
  };
  const std::array cases{
      Case{"SILICON_LOGIC",
           {{"MODE", SerializationContext::parameter(0)},
            {"A_WIDTH", SerializationContext::parameter(3)},
            {"B_WIDTH", SerializationContext::parameter(3)}},
           "AndGate"},
      Case{"SILICON_COMPARE",
           {{"WIDTH", SerializationContext::parameter(3)},
            {"MODE", SerializationContext::parameter(2)},
            {"SIGNED", SerializationContext::parameter(1)}},
           "Comparator"},
      Case{"SILICON_SHIFT",
           {{"WIDTH", SerializationContext::parameter(3)},
            {"B_WIDTH", SerializationContext::parameter(3)},
            {"DIRECTION", SerializationContext::parameter(1)},
            {"ARITHMETIC", SerializationContext::parameter(1)}},
           "Shifter"},
  };
  for (const auto& item : cases) {
    SCOPED_TRACE(item.type);
    auto  design       = expression("$eq", 3, 3, 1);
    auto& cell         = design["modules"]["top"]["cells"]["op"];
    cell["type"]       = item.type;
    cell["parameters"] = item.parameters;
    if (std::string_view(item.type) == "SILICON_SHIFT") {
      auto& y = cell["connections"]["Y"];
      y.push_back(9);
      y.push_back(10);
    }
    const auto circuit = SILICON::yosys::deserialize(design.dump());
    EXPECT_EQ(componentTypes(circuit).count(item.component), 1);
    if (auto comparator = findComponent<Comparator>(circuit)) {
      EXPECT_EQ(comparator->getPropertyValue<std::string>("mode"), "<=");
      EXPECT_TRUE(comparator->getPropertyValue<bool>("signed"));
    }
    if (auto shifter = findComponent<Shifter>(circuit)) {
      EXPECT_EQ(shifter->getPropertyValue<std::string>("mode"),
                std::string(Shifter::RIGHT_MODE));
      EXPECT_TRUE(shifter->getPropertyValue<bool>("signed"));
    }
  }
}

TEST(YosysLegalizationEndToEndTest, ImportsMultiplyDivideAndModuloFromVerilog)
{
#ifdef SILICON_TEST_YOSYS_PLUGIN_AVAILABLE
  for (const bool sign : {false, true}) {
    for (const auto op : {"*", "/", "%"}) {
      SCOPED_TRACE(std::format("{} signed={}", op, sign));
      const auto source =
          std::format("module top(input {} [3:0] a, input {} [3:0] b, output [3:0] y); "
                      "assign y = a {} b; endmodule",
                      sign ? "signed" : "", sign ? "signed" : "", op);
      const auto circuit        = std::make_shared<Circuit>(importVerilog(source, "top"));
      const bool multiplication = std::string_view(op) == "*";
      EXPECT_EQ(componentTypes(*circuit).count(multiplication ? "Multiplier" : "Divider"),
                1);
      const int lhs      = sign ? -7 : 9;
      const int expected = multiplication                ? lhs * 2
                           : std::string_view(op) == "/" ? lhs / 2
                                                         : lhs % 2;
      EXPECT_EQ(evaluateBinaryCircuit(circuit, 9, 2), valueFor(4, expected & 15));
      if (!multiplication) {
        EXPECT_EQ(evaluateBinaryCircuit(circuit, 9, 0), BusValue(4, State::UNKNOWN));
      }
    }
  }
#else
  GTEST_SKIP() << "The SILICON Yosys plugin is unavailable";
#endif
}

TEST(YosysLegalizationEndToEndTest,
     ImportsMultiplyDivideAndModuloWithMixedWidthsAndSignedness)
{
#ifndef SILICON_TEST_YOSYS_PLUGIN_AVAILABLE
  GTEST_SKIP() << "The SILICON Yosys plugin is unavailable";
#endif
  for (const auto type : {"$mul", "$div", "$mod"}) {
    for (const bool aSigned : {false, true}) {
      for (const bool bSigned : {false, true}) {
        for (const int yWidth : {2, 6}) {
          const auto op     = std::string_view(type) == "$mul"   ? "*"
                              : std::string_view(type) == "$div" ? "/"
                                                                 : "%";
          const auto source = std::format(
              "module top(input {} [2:0] a, input {} [4:0] b, output [{}:0] y); "
              "assign y = a {} b; endmodule",
              aSigned ? "signed" : "", bSigned ? "signed" : "", yWidth - 1, op);
          const auto mapped = nlohmann::json::parse(
              SILICON::yosys::elaborateHierarchy(SILICON::verilog::read(source)));
          const auto circuit = std::make_shared<Circuit>(
              SILICON::yosys::deserialize(mapped.dump(), "top"));
          const bool  multiplication = std::string_view(type) == "$mul";
          const auto& cell = mapped.at("modules").at("top").at("cells").begin().value();
          EXPECT_EQ(cell.at("type"),
                    multiplication ? "SILICON_MULTIPLIER" : "SILICON_DIVIDER");
          EXPECT_EQ(std::stoi(cell.at("parameters").at("SIGNED").get<std::string>(),
                              nullptr, 2),
                    aSigned && bSigned);
          EXPECT_FALSE(cell.at("parameters").contains("A_SIGNED"));
          EXPECT_FALSE(cell.at("parameters").contains("B_SIGNED"));
          const auto component =
              multiplication
                  ? std::static_pointer_cast<Component>(
                        findComponent<Multiplier>(*circuit))
                  : std::static_pointer_cast<Component>(findComponent<Divider>(*circuit));
          ASSERT_TRUE(component);
          EXPECT_EQ(component->getPropertyValue<bool>("signed"), aSigned && bSigned);
          for (const unsigned a : {0u, 1u, 3u, 7u}) {
            for (const unsigned b : {0u, 1u, 3u, 16u, 31u}) {
              SCOPED_TRACE(std::format("{} {} {} {}: {}, {}", type, aSigned, bSigned,
                                       yWidth, a, b));
              const auto actual = evaluateBinaryCircuit(circuit, a, b);
              if (!multiplication && b == 0) {
                EXPECT_EQ(actual, BusValue(yWidth, State::UNKNOWN));
                continue;
              }
              const int lhs = aSigned && bSigned && a >= 4 ? static_cast<int>(a) - 8 : a;
              const int rhs =
                  aSigned && bSigned && b >= 16 ? static_cast<int>(b) - 32 : b;
              const int expected = multiplication                     ? lhs * rhs
                                   : std::string_view(type) == "$div" ? lhs / rhs
                                                                      : lhs % rhs;
              EXPECT_EQ(actual, valueFor(yWidth, expected & ((1u << yWidth) - 1)));
            }
          }
          // Export and re-import preserve the observable result, including truncation.
          const auto roundTripped = std::make_shared<Circuit>(
              SILICON::yosys::deserialize(SILICON::yosys::serialize(*circuit, "top")));
          EXPECT_EQ(evaluateBinaryCircuit(roundTripped, 7, 3),
                    evaluateBinaryCircuit(circuit, 7, 3));
        }
      }
    }
  }
}

TEST(YosysLegalizationEndToEndTest, PreservesUnmappedArithmeticWidths)
{
#ifndef SILICON_TEST_YOSYS_PLUGIN_AVAILABLE
  GTEST_SKIP() << "The SILICON Yosys plugin is unavailable";
#endif
  for (const auto type : {"$add", "$sub"}) {
    auto design = subtractionDesign(3, 5, 4, false, false);
    onlyModule(design)["cells"].begin().value()["type"] = type;
    const auto mapped =
        nlohmann::json::parse(SILICON::yosys::elaborateHierarchy(design.dump()));
    const auto& cell = mapped.at("modules").at("top").at("cells").begin().value();
    EXPECT_EQ(cell.at("type"), type);
    const auto circuit =
        std::make_shared<Circuit>(SILICON::yosys::deserialize(mapped.dump(), "top"));
    EXPECT_EQ(evaluateBinaryCircuit(circuit, 2, 5),
              valueFor(4, std::string_view(type) == "$add" ? 7 : 13));
  }
}

TEST(YosysLegalizationEndToEndTest, PreservesScalarAsyncEnableStorage)
{
#ifndef SILICON_TEST_YOSYS_PLUGIN_AVAILABLE
  GTEST_SKIP() << "The SILICON Yosys plugin is unavailable";
#endif
  for (const bool positiveClock : {false, true}) {
    const auto source =
        std::format("module top(input clk, input rst, input en, input d, output reg q); "
                    "always @({} clk or posedge rst) "
                    "if (rst) q <= 1'b0; else if (en) q <= d; endmodule",
                    positiveClock ? "posedge" : "negedge");
    const auto mapped = nlohmann::json::parse(
        SILICON::yosys::elaborateHierarchy(SILICON::verilog::read(source)));
    const auto& cell = mapped.at("modules").at("top").at("cells").begin().value();
    EXPECT_EQ(cell.at("type"), "$adffe");
    const auto circuit  = SILICON::yosys::deserialize(mapped.dump(), "top");
    const auto flipFlop = findComponent<EFlipFlop>(circuit);
    ASSERT_TRUE(flipFlop);
    EXPECT_EQ(flipFlop->getPropertyValue<std::string>("triggerEdge"),
              positiveClock ? "PET" : "NET");
  }
}

#ifdef SILICON_TEST_YOSYS_PLUGIN_AVAILABLE
TEST(YosysLegalizationTest, ShiftxKeepSurvivesOptCleanOnOnlyFinalMux)
{
  using Json = nlohmann::json;
  for (bool signedOffset : {false, true})
    for (int dataWidth : {1, 5})
      for (int outputWidth : {1, 8})
        for (bool keep : {false, true}) {
          Json source =
              expression("$shiftx", dataWidth, 3, outputWidth, false, signedOffset);
          auto& module       = onlyModule(source);
          auto& cell         = module["cells"]["op"];
          cell["attributes"] = {{"keep", keep ? "1" : "0"},
                                {"source_marker", "original"}};
          for (const auto name : {"A", "B"})
            module["ports"][name] = {{"direction", "input"},
                                     {"bits", cell["connections"][name]}};
          module["netnames"]["unused_result"] = {{"hide_name", 0},
                                                 {"bits", cell["connections"]["Y"]}};
          const auto lowered =
              Json::parse(legalizeExpressions(source.dump(), "silicon_shift"));
          unsigned protectedCells = 0;
          for (const auto& replacement : onlyModule(lowered).at("cells")) {
            const auto attributes = replacement.value("attributes", Json::object());
            EXPECT_FALSE(attributes.contains("source_marker"));
            if (attributes.contains("keep")) {
              ++protectedCells;
              EXPECT_EQ(replacement.at("type"), "$mux");
              EXPECT_EQ(replacement.at("connections").at("Y").at(0),
                        onlyModule(lowered)
                            .at("netnames")
                            .at("unused_result")
                            .at("bits")
                            .at(0));
            }
          }
          EXPECT_EQ(protectedCells, keep ? 1u : 0u);
          const auto cleaned =
              Json::parse(legalizeExpressions(source.dump(), "silicon_shift\nopt_clean"));
          EXPECT_EQ(onlyModule(cleaned).at("cells").empty(), !keep);
          if (keep) {
            unsigned remainingKeep = 0;
            for (const auto& replacement : onlyModule(cleaned).at("cells"))
              remainingKeep +=
                  replacement.value("attributes", Json::object()).contains("keep");
            EXPECT_EQ(remainingKeep, 1u);
          }
        }
}
#endif
