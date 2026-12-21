#include "yosys_test_helpers.hpp"

#include <core/elaboration.hpp>

namespace {

std::shared_ptr<Memory> makeRam(bool initialized = true)
{
  auto ram = std::make_shared<Memory>();
  ram->setProperty("type", std::string("RAM"));
  ram->setGeometry(8, 2, 3);
  if (initialized)
    ram->setBinaryDocument("initial", std::make_shared<const std::vector<std::uint8_t>>(
                                          std::vector<std::uint8_t>{0x12, 0x34, 0x56}));
  return ram;
}

std::shared_ptr<Memory> findRam(const Circuit& circuit)
{
  for (const auto& component : componentsIn(circuit))
    if (auto ram = std::dynamic_pointer_cast<Memory>(component); ram && ram->isWritable())
      return ram;
  return nullptr;
}

Circuit ramWithPorts(const std::shared_ptr<Memory>& ram)
{
  Component_set                    components{ram};
  const std::array<std::string, 5> names{"a", "b", "d", "we", "clk"};
  for (std::size_t i = 0; i < names.size(); ++i) {
    const auto& bus = ram->inputBuses()[i];
    if (bus.size() == 1)
      components.insert(std::make_shared<DummyInputComponent>(bus, names[i]));
    else
      components.insert(std::make_shared<DummyBusInputComponent>(bus, names[i]));
  }
  components.insert(
      std::make_shared<DummyBusOutputComponent>(ram->outputBuses()[0], "q"));
  return Circuit(components, false);
}

nlohmann::json& memoryCell(nlohmann::json& json, std::string_view type = "$mem_v2")
{
  for (auto& cell : json["modules"]["component_test"]["cells"])
    if (cell.at("type") == type)
      return cell;
  throw std::runtime_error("Missing memory cell");
}

std::map<std::string, Bus> memoryCircuitPorts(const Circuit& circuit)
{
  std::map<std::string, Bus> ports;
  for (const auto& component : componentsIn(circuit)) {
    const auto role = component->metadata().portRole;
    if (role == PortRole::Input || role == PortRole::Output)
      ports.emplace(component->getPropertyValue<std::string>("name").value(),
                    role == PortRole::Input ? component->outputBuses()[0]
                                            : component->inputBuses()[0]);
  }
  return ports;
}

}  // namespace

TEST(YosysMemoryTest, TypeControlsExportedWritePorts)
{
  auto memory = std::make_shared<Memory>();
  memory->setBinaryDocument("program",
                            std::make_shared<const std::vector<std::uint8_t>>());
  memory->setProperty("readPorts", 2);
  for (const auto type : {"ROM", "RAM", "ROM"}) {
    memory->setProperty("type", std::string(type));
    auto        json     = exportComponent(memory);
    const auto& cell     = memoryCell(json);
    const bool  writable = memory->isWritable();
    EXPECT_EQ(std::stoul(cell["parameters"]["WR_PORTS"].get<std::string>(), nullptr, 2),
              writable ? 1 : 0);
    EXPECT_EQ(std::stoul(cell["parameters"]["RD_PORTS"].get<std::string>(), nullptr, 2),
              2);
    EXPECT_EQ(cell["connections"]["WR_ADDR"].size(), writable ? 1 : 0);
    EXPECT_EQ(cell["connections"]["WR_DATA"].size(), writable ? 8 : 0);
    EXPECT_EQ(cell["connections"]["WR_EN"].size(), writable ? 8 : 0);
    EXPECT_EQ(cell["connections"]["WR_CLK"].size(), writable ? 1 : 0);
    EXPECT_EQ(cell["parameters"]["RD_TRANSPARENCY_MASK"], writable ? "00" : "0");
    EXPECT_EQ(cell["parameters"]["RD_COLLISION_X_MASK"], writable ? "00" : "0");
    EXPECT_EQ(json["modules"]["component_test"]["cells"].size(), 1);
  }
}

TEST(YosysRamTest, ExportsIndependentAddressesWithImmutableInitialContents)
{
  auto       ram     = makeRam();
  auto       circuit = std::make_shared<Circuit>(ramWithPorts(ram));
  Simulator  simulator(circuit);
  const auto set = [&](std::size_t port, std::uint64_t value) {
    EXPECT_EQ(simulator.setBus(ram->inputBuses()[port],
                               valueFor(ram->inputBuses()[port], value)),
              Simulator::RunResult::Completed);
  };
  set(0, 0);
  set(1, 0);
  set(3, 0);
  set(4, 0);
  set(2, 0xFF);
  set(3, 0xFF);
  set(4, 1);
  EXPECT_EQ(ram->outputBuses()[0].getCurrentValue(), valueFor(8, 0xFF));
  auto        json = exportComponent(ram);
  const auto& cell = memoryCell(json);
  EXPECT_EQ(cell.at("parameters").at("INIT"), "010101100011010000010010");
  EXPECT_EQ(cell.at("parameters").at("WR_CLK_POLARITY"), "1");
  EXPECT_EQ(cell.at("connections").at("WR_EN").size(), 8);
  EXPECT_NE(cell.at("connections").at("RD_ADDR"), cell.at("connections").at("WR_ADDR"));
  EXPECT_EQ(json.at("modules").at("component_test").at("cells").size(), 1);
  EXPECT_THROW((void)SILICON::yosys::deserialize(json.dump(), "component_test"),
               std::runtime_error);
}

TEST(YosysRamTest, DerivedGeometryExportsUninitializedMemoryAndRejectsMissingDocuments)
{
  auto ram = std::make_shared<Memory>();
  ram->setProperty("type", std::string("RAM"));
  ram->setGeometry(8, 1);
  EXPECT_NO_THROW((void)exportComponent(ram));
  ram->setBinaryDocument("missing", nullptr);
  EXPECT_THROW((void)exportComponent(ram), std::runtime_error);
}

TEST(YosysRamTest, ExportsPartialWordsWithoutChangingConfiguredGeometry)
{
  auto ram = std::make_shared<Memory>();
  ram->setProperty("type", std::string("RAM"));
  ram->setGeometry(10, 2, 3);
  ram->setBinaryDocument("partial", std::make_shared<const std::vector<std::uint8_t>>(
                                        std::vector<std::uint8_t>{0xFF, 0xFF, 0xFF}));
  auto        json       = exportComponent(ram);
  const auto& parameters = memoryCell(json)["parameters"];
  EXPECT_EQ(std::stoul(parameters["SIZE"].get<std::string>(), nullptr, 2), 3);
  EXPECT_EQ(parameters["INIT"], std::string(6, '0') + std::string(24, '1'));
  EXPECT_EQ(ram->getPropertyValue<int>("depthOverride"), 3);
}

#if !defined(__EMSCRIPTEN__) && defined(SILICON_TEST_YOSYS_EXECUTABLE)

TEST(YosysMemoryTest, RequiresExplicitPortCountsAndMatchingBuses)
{
  for (const bool writable : {false, true}) {
    SCOPED_TRACE(writable ? "RAM" : "ROM");
    auto memory = makeRam();
    memory->setProperty("type", std::string(writable ? "RAM" : "ROM"));
    memory->setProperty("readPorts", 2);
    const auto original = nlohmann::json::parse(SILICON::yosys::elaborateHierarchy(
        SILICON::yosys::serialize(circuitWithBoundaryPorts(memory), "component_test")));
    for (const auto parameter : {"RD_PORTS", "WR_PORTS"}) {
      auto missing = original;
      memoryCell(missing, "SILICON_MEMORY")["parameters"].erase(parameter);
      EXPECT_THROW((void)SILICON::yosys::deserialize(missing.dump(), "component_test"),
                   std::runtime_error);
    }
    for (const auto [parameter, value] :
         std::array<std::pair<const char*, const char*>, 5>{
             {{"RD_PORTS", "0"},
              {"RD_PORTS", "11"},
              {"WR_PORTS", "10"},
              {"WR_PORTS", "x"},
              {"WR_PORTS", writable ? "0" : "1"}}}) {
      auto malformed                                                   = original;
      memoryCell(malformed, "SILICON_MEMORY")["parameters"][parameter] = value;
      EXPECT_THROW((void)SILICON::yosys::deserialize(malformed.dump(), "component_test"),
                   std::runtime_error)
          << parameter << "=" << value;
    }
    for (const auto port :
         {"RD_ADDR", "RD_DATA", "WR_ADDR", "WR_DATA", "WR_EN", "WR_CLK"}) {
      auto  malformed = original;
      auto& bits      = memoryCell(malformed, "SILICON_MEMORY")["connections"][port];
      if (bits.empty())
        bits.push_back("0");
      else
        bits.erase(0);
      EXPECT_THROW((void)SILICON::yosys::deserialize(malformed.dump(), "component_test"),
                   std::runtime_error)
          << port;
    }
  }
}

TEST(YosysRamTest, PreservesWiderAddressBusesAndAllUnknownInitialization)
{
  auto ram = makeRam(false);
  ram->setProperty("addressWidth", 4);
  auto original = nlohmann::json::parse(
      SILICON::yosys::serialize(ramWithPorts(ram), "component_test"));
  auto restored = findRam(SILICON::yosys::deserialize(
      SILICON::yosys::elaborateHierarchy(original.dump()), "component_test"));
  ASSERT_TRUE(restored);
  EXPECT_FALSE(restored->memoryImageSnapshot());
  EXPECT_EQ(restored->inputBuses().size(), 5);
  EXPECT_EQ(restored->inputBuses()[0].size(), 4);
  auto exported           = exportComponent(restored);
  auto originalParameters = memoryCell(original).at("parameters");
  auto exportedParameters = memoryCell(exported).at("parameters");
  // MEMID is generated from the component's position in each serialized circuit.
  originalParameters.erase("MEMID");
  exportedParameters.erase("MEMID");
  EXPECT_EQ(originalParameters, exportedParameters);
}

TEST(YosysRamTest, RejectsUnsupportedConfigurationsAndMixedUnknownInit)
{
  const auto original        = nlohmann::json::parse(SILICON::yosys::elaborateHierarchy(
      SILICON::yosys::serialize(ramWithPorts(makeRam()), "component_test")));
  const auto rejectParameter = [&](const std::string& name, const std::string& value) {
    auto json                                              = original;
    memoryCell(json, "SILICON_MEMORY")["parameters"][name] = value;
    EXPECT_THROW((void)SILICON::yosys::deserialize(json.dump(), "component_test"),
                 std::runtime_error)
        << name;
  };
  for (const auto parameter : {"WIDTH", "SIZE", "ABITS"})
    rejectParameter(parameter, "0");
  rejectParameter("INIT", std::string(23, '0') + 'x');
  rejectParameter("INIT", std::string(24, 'z'));
  rejectParameter("INIT", "0");
  for (const auto port : {"WR_DATA", "WR_EN", "RD_ADDR", "WR_CLK", "RD_DATA"}) {
    auto json                                               = original;
    memoryCell(json, "SILICON_MEMORY")["connections"][port] = nlohmann::json::array();
    EXPECT_THROW((void)SILICON::yosys::deserialize(json.dump(), "component_test"),
                 std::runtime_error)
        << port;
  }
}

  #ifdef SILICON_TEST_YOSYS_PLUGIN_AVAILABLE
TEST(YosysRamTest, LowersSinglePortMemoryAndPreservesItsContract)
{
  const auto passes =
      std::format("read_verilog -lib -D SILICON_BLACKBOX \"{}/silicon_cells.v\"\n"
                  "silicon_memory_lower\nopt_clean\nsilicon_validate",
                  SILICON_TEST_YOSYS_RESOURCE_DIR);
  for (bool initialized : {false, true}) {
    auto ram = makeRam(initialized);
    ram->setProperty("addressWidth", 4);
    auto source = nlohmann::json::parse(
        SILICON::yosys::serialize(ramWithPorts(ram), "component_test"));
    const auto original = memoryCell(source);
    const auto lowered =
        nlohmann::json::parse(legalizeExpressions(source.dump(), passes));
    const auto& cells = lowered.at("modules").at("component_test").at("cells");
    ASSERT_EQ(cells.size(), 1);
    const auto& cell = cells.begin().value();
    EXPECT_EQ(cell.at("type"), "SILICON_MEMORY");
    EXPECT_EQ(cell.at("parameters").size(), 7);
    EXPECT_EQ(cell.at("connections").size(), 6);
    EXPECT_EQ(
        std::stoul(cell.at("parameters").at("RD_PORTS").get<std::string>(), nullptr, 2),
        1);
    EXPECT_EQ(
        std::stoul(cell.at("parameters").at("WR_PORTS").get<std::string>(), nullptr, 2),
        1);
    for (const auto key : {"WIDTH", "SIZE", "ABITS", "INIT"})
      EXPECT_EQ(cell.at("parameters").at(key), original.at("parameters").at(key));
    const auto& ports = lowered.at("modules").at("component_test").at("ports");
    for (const auto& [key, port] :
         std::array<std::pair<const char*, const char*>, 6>{{{"RD_ADDR", "a"},
                                                             {"WR_ADDR", "b"},
                                                             {"RD_DATA", "q"},
                                                             {"WR_DATA", "d"},
                                                             {"WR_EN", "we"},
                                                             {"WR_CLK", "clk"}}})
      EXPECT_EQ(cell.at("connections").at(key), ports.at(port).at("bits"));
    auto restored =
        findRam(SILICON::yosys::deserialize(lowered.dump(), "component_test"));
    ASSERT_TRUE(restored);
    EXPECT_EQ(restored->memoryDepth(), 3);
    EXPECT_EQ(restored->inputBuses()[0].size(), 4);
    EXPECT_EQ(static_cast<bool>(restored->memoryImageSnapshot()), initialized);
    if (initialized) {
      EXPECT_EQ(*restored->binaryContentsSnapshot(), *ram->binaryContentsSnapshot());
      EXPECT_EQ(restored->getPropertyValue<std::string>("binaryContents"), "initial");
    }
    const auto second =
        nlohmann::json::parse(legalizeExpressions(lowered.dump(), passes));
    EXPECT_EQ(second.at("modules").at("component_test").at("cells"), cells);
  }
}

TEST(YosysMemoryTest, LowersBothModesWithoutSplittingReadPorts)
{
  const auto passes =
      std::format("read_verilog -lib -D SILICON_BLACKBOX \"{}/silicon_cells.v\"\n"
                  "silicon_memory_lower\nopt_clean\nsilicon_validate",
                  SILICON_TEST_YOSYS_RESOURCE_DIR);
  for (const bool writable : {false, true}) {
    auto memory = makeRam();
    memory->setProperty("type", std::string(writable ? "RAM" : "ROM"));
    memory->setProperty("readPorts", 3);
    const auto raw = nlohmann::json::parse(
        SILICON::yosys::serialize(circuitWithBoundaryPorts(memory), "component_test"));
    const auto  lowered = nlohmann::json::parse(legalizeExpressions(raw.dump(), passes));
    const auto& cells   = lowered.at("modules").at("component_test").at("cells");
    ASSERT_EQ(cells.size(), 1);
    const auto& cell = cells.begin().value();
    EXPECT_EQ(cell.at("type"), "SILICON_MEMORY");
    EXPECT_EQ(cell.at("parameters").size(), 7);
    EXPECT_EQ(
        std::stoul(cell.at("parameters").at("RD_PORTS").get<std::string>(), nullptr, 2),
        3);
    EXPECT_EQ(
        std::stoul(cell.at("parameters").at("WR_PORTS").get<std::string>(), nullptr, 2),
        writable ? 1 : 0);
    EXPECT_EQ(cell.at("connections").at("RD_ADDR").size(), 6);
    EXPECT_EQ(cell.at("connections").at("RD_DATA").size(), 24);
    for (const auto port : {"WR_ADDR", "WR_DATA", "WR_EN", "WR_CLK"})
      EXPECT_EQ(cell.at("connections").at(port).empty(), !writable) << port;
    const auto second =
        nlohmann::json::parse(legalizeExpressions(lowered.dump(), passes));
    EXPECT_EQ(second.at("modules").at("component_test").at("cells"), cells);
    const auto imported = SILICON::yosys::deserialize(lowered.dump(), "component_test");
    EXPECT_EQ(componentTypes(imported).count("Memory"), 1);
    EXPECT_EQ(findComponent<Memory>(imported)->readPortCount(), 3);
  }
}

TEST(YosysRamTest, MemoryLoweringRejectsUnsupportedWritableCells)
{
  const auto original        = exportComponent(makeRam());
  const auto rejectParameter = [&](const std::string& name, const std::string& value) {
    auto json                            = original;
    memoryCell(json)["parameters"][name] = value;
    EXPECT_THROW((void)legalizeExpressions(json.dump(), "silicon_memory_lower"),
                 std::exception)
        << name;
  };
  for (const auto name :
       {"WR_CLK_ENABLE", "WR_CLK_POLARITY", "RD_PORTS", "SIZE", "ABITS"})
    rejectParameter(name, "0");
  for (const auto name : {"OFFSET", "RD_CLK_ENABLE", "RD_TRANSPARENCY_MASK",
                          "RD_COLLISION_X_MASK", "RD_WIDE_CONTINUATION",
                          "WR_WIDE_CONTINUATION", "RD_CE_OVER_SRST", "WR_PRIORITY_MASK"})
    rejectParameter(name, "1");
  rejectParameter("WR_PORTS", "10");
  rejectParameter("WR_PORTS", "x");
  rejectParameter("INIT", std::string(23, '0') + 'x');
  for (const auto port : {"RD_EN", "RD_ARST", "RD_SRST", "WR_DATA", "WR_EN", "WR_ADDR",
                          "RD_ADDR", "WR_CLK", "RD_CLK"}) {
    auto json                             = original;
    memoryCell(json)["connections"][port] = nlohmann::json::array();
    EXPECT_THROW((void)legalizeExpressions(json.dump(), "silicon_memory_lower"),
                 std::exception)
        << port;
  }
}
  #endif

TEST(YosysRamTest, VerilogRoundTripPreservesIndependentPortsAndMaskedWrites)
{
  for (bool initialized : {false, true}) {
    auto ram    = makeRam(initialized);
    auto source = SILICON::verilog::write(ramWithPorts(ram), "ram");
    for (int round = 0; round < 2; ++round) {
      auto circuit = std::make_shared<Circuit>(importVerilog(source, "ram"));
      EXPECT_EQ(componentTypes(*circuit).count("Memory"), 1);
      auto restored = findRam(*circuit);
      ASSERT_TRUE(restored);
      EXPECT_EQ(restored->memoryDepth(), 3);
      const auto ports = memoryCircuitPorts(*circuit);
      Simulator  simulator(circuit);
      const auto set = [&](const std::string& name, std::uint64_t value) {
        EXPECT_EQ(simulator.setBus(ports.at(name), valueFor(ports.at(name), value)),
                  Simulator::RunResult::Completed);
      };
      set("a", 1);
      set("b", 1);
      set("we", 0);
      set("clk", 0);
      set("we", 0xFF);
      set("d", 0xA5);
      set("clk", 1);
      EXPECT_EQ(ports.at("q").getCurrentValue(), valueFor(8, 0xA5));
      set("we", 0);
      EXPECT_EQ(ports.at("q").getCurrentValue(), valueFor(8, 0xA5));
      set("clk", 0);
      set("we", 0x0F);
      set("d", 0x3C);
      set("clk", 1);
      EXPECT_EQ(ports.at("q").getCurrentValue(), valueFor(8, 0xAC));
      set("we", 0);
      EXPECT_EQ(ports.at("q").getCurrentValue(), valueFor(8, 0xAC));
      source = SILICON::verilog::write(*circuit, "ram");
    }
  }
}

TEST(YosysRamTest, RejectsUnsupportedSinglePortConfigurations)
{
  const std::array<std::string, 2> sources{
      "module bad(input c,a,d,w,output reg q); reg m[0:1]; always @(negedge c) if(w) "
      "m[a]<=d; always @* if(!w) q=m[a]; endmodule",
      "module bad(input c,a,d,w,output reg q); reg m[0:1]; initial m[0]=0; always "
      "@(posedge c) if(w) m[a]<=d; always @* if(!w) q=m[a]; endmodule"};
  for (const auto& source : sources)
    EXPECT_THROW((void)importVerilog(source, "bad"), std::exception) << source;
}

TEST(YosysRamTest, ImportsDualReadRamAndPreservesMaskedWrites)
{
  std::string source =
      "module regs(input clk, input [1:0] a,b,waddr, input [3:0] d,mask,"
      "output [3:0] q,r); reg [3:0] mem[0:3];"
      "genvar i; generate for(i=0;i<4;i=i+1) begin "
      "always @(posedge clk) if(mask[i]) mem[waddr][i]<=d[i]; end endgenerate "
      "assign q=mem[a]; assign r=mem[b]; endmodule";
  for (int round = 0; round < 2; ++round) {
    auto       circuit = std::make_shared<Circuit>(importVerilog(source, "regs"));
    const auto ram     = findRam(*circuit);
    ASSERT_TRUE(ram);
    EXPECT_EQ(ram->readPortCount(), 2);
    EXPECT_EQ(componentTypes(*circuit).count("Memory"), 1);
    EXPECT_EQ(componentTypes(*circuit).count("Register"), 0);
    const auto ports = memoryCircuitPorts(*circuit);
    Simulator  simulator(circuit);
    const auto set = [&](const std::string& name, std::uint64_t value) {
      ASSERT_EQ(simulator.setBus(ports.at(name), valueFor(ports.at(name), value)),
                Simulator::RunResult::Completed);
    };
    const auto write = [&](unsigned address, unsigned data, unsigned mask) {
      set("clk", 0);
      set("waddr", address);
      set("d", data);
      set("mask", mask);
      set("clk", 1);
    };
    set("clk", 0);
    set("mask", 0);
    set("a", 1);
    set("b", 2);
    write(1, 10, 15);
    write(2, 5, 15);
    EXPECT_EQ(ports.at("q").getCurrentValue(), valueFor(4, 10));
    EXPECT_EQ(ports.at("r").getCurrentValue(), valueFor(4, 5));
    write(1, 3, 3);
    EXPECT_EQ(ports.at("q").getCurrentValue(), valueFor(4, 11));
    EXPECT_EQ(ports.at("r").getCurrentValue(), valueFor(4, 5));
    write(2, 15, 0);
    EXPECT_EQ(ports.at("r").getCurrentValue(), valueFor(4, 5));
    set("a", 2);
    set("b", 1);
    EXPECT_EQ(ports.at("q").getCurrentValue(), valueFor(4, 5));
    EXPECT_EQ(ports.at("r").getCurrentValue(), valueFor(4, 11));
    source = SILICON::verilog::write(*circuit, "regs");
  }
}

TEST(YosysRamTest, RejectsMalformedDualReadRamPorts)
{
  auto ram = makeRam(false);
  ram->setProperty("readPorts", 2);
  const auto original = nlohmann::json::parse(SILICON::yosys::elaborateHierarchy(
      SILICON::yosys::serialize(circuitWithBoundaryPorts(ram), "component_test")));
  for (const auto parameter : {"0", "11"}) {
    auto json                                                    = original;
    memoryCell(json, "SILICON_MEMORY")["parameters"]["RD_PORTS"] = parameter;
    EXPECT_THROW((void)SILICON::yosys::deserialize(json.dump(), "component_test"),
                 std::runtime_error);
  }
  for (const auto port : {"RD_ADDR", "RD_DATA"}) {
    auto json = original;
    memoryCell(json, "SILICON_MEMORY")["connections"][port].erase(0);
    EXPECT_THROW((void)SILICON::yosys::deserialize(json.dump(), "component_test"),
                 std::runtime_error);
  }
}

TEST(YosysRamTest, ImportsMixedRomAndSinglePortRam)
{
  auto circuit = importVerilog("module mixed(input c,input [1:0] a,input [7:0] d,input "
                               "w,output [7:0] q,output [7:0] r);"
                               "reg [7:0] ram[0:2]; reg [7:0] rom[0:3];"
                               "initial begin rom[0]=1;rom[1]=2;rom[2]=3;rom[3]=4;end "
                               "always @(posedge c) if(w) ram[a]<=d; "
                               "assign q=ram[a];assign r=rom[a];endmodule",
                               "mixed");
  EXPECT_TRUE(findRam(circuit));
  EXPECT_EQ(componentTypes(circuit).count("Memory"), 2);
  EXPECT_EQ(std::ranges::count_if(componentsIn(circuit),
                                  [](const auto& component) {
                                    const auto memory =
                                        std::dynamic_pointer_cast<Memory>(component);
                                    return memory && !memory->isWritable();
                                  }),
            1);
}

TEST(YosysRamTest, ProjectConversionCreatesAndRehydratesRamBinaryDocument)
{
  const SILICON::project::Document source{
      "code/ram.v", "module ram(input c,a,d,w,output q); reg mem[0:1];"
                    "initial begin mem[0]=0;mem[1]=1;end "
                    "always @(posedge c) if(w) mem[a]<=d; assign q=mem[a];endmodule"};
  SILICON::project::ProjectContext project;
  project.setDocuments({source});
  auto registry = ComponentRegistry::empty();
  registerAllComponents(registry);
  SILICON::project::ProjectCircuitResolver resolver(project, registry);
  auto prepared = SILICON::conversion::prepareDocumentConversion(
      source, SILICON::project::DocumentType::Circuit, project.documents().getDocuments(),
      registry, resolver);
  const std::array<std::string, 1> selected{"ram"};
  const auto                       converted = prepared.execute(selected);
  ASSERT_EQ(converted.documents.size(), 2);
  for (const auto& document : converted.documents) {
    if (std::holds_alternative<Circuit>(document.payload))
      project.upsertDocument(
          {document.path, std::get<Circuit>(document.payload).serialize()});
    else
      project.upsertDocument(
          {document.path,
           std::get<SILICON::conversion::BinarySource>(document.payload).contents});
  }
  auto ram = findRam(resolver.resolve("ram").circuit);
  ASSERT_TRUE(ram);
  ASSERT_TRUE(ram->memoryImageSnapshot());
  EXPECT_EQ(ram->memoryImageSnapshot()->word(0), valueFor(1, 0));
  EXPECT_EQ(ram->memoryImageSnapshot()->word(1), valueFor(1, 1));
  project.renameDocument(
      "bin/" + ram->getPropertyValue<std::string>("binaryContents").value(),
      "bin/renamed");
  auto renamed = findRam(resolver.resolve("ram").circuit);
  EXPECT_EQ(renamed->getPropertyValue<std::string>("binaryContents"), "renamed");
  EXPECT_TRUE(renamed->memoryImageSnapshot());
}

TEST(YosysMemoryTest, SingletonClockedRomUsesIndependentDataRegisters)
{
  for (const unsigned short width : {1, 8}) {
    auto memory = std::make_shared<Memory>();
    memory->setProperty("readPorts", 2);
    memory->setGeometry(width, 3, 1);
    MemoryImage::Bits bits(width);
    bits.set(0);
    memory->setProperty("binaryContents", std::string("singleton"));
    memory->setMemoryImage(
        std::make_shared<const MemoryImage>(std::move(bits), width, 1));
    const Bus clk(1), en(1);
    Circuit   source(
        Component_set{
            memory, std::make_shared<DummyInputComponent>(clk, "clk"),
            std::make_shared<DummyInputComponent>(en, "en"),
            std::make_shared<DummyBusInputComponent>(memory->inputBuses()[0], "a"),
            std::make_shared<DummyBusInputComponent>(memory->inputBuses()[1], "b"),
            std::make_shared<DummyBusOutputComponent>(memory->outputBuses()[0], "q"),
            std::make_shared<DummyBusOutputComponent>(memory->outputBuses()[1], "r")},
        false);
    auto raw = nlohmann::json::parse(SILICON::yosys::serialize(source, "component_test"));
    auto&       cell  = memoryCell(raw);
    const auto& ports = raw.at("modules").at("component_test").at("ports");
    cell["parameters"]["RD_CLK_ENABLE"]   = "11";
    cell["parameters"]["RD_CLK_POLARITY"] = "01";
    cell["connections"]["RD_CLK"]         = {ports.at("clk").at("bits")[0],
                                             ports.at("clk").at("bits")[0]};
    cell["connections"]["RD_EN"]          = {ports.at("en").at("bits")[0],
                                             ports.at("en").at("bits")[0]};
    auto circuit = std::make_shared<Circuit>(SILICON::yosys::deserialize(
        SILICON::yosys::elaborateHierarchy(raw.dump()), "component_test"));
    EXPECT_EQ(componentTypes(*circuit).count("Memory"), 1);
    EXPECT_EQ(componentTypes(*circuit).count("Register"), 2);
    const auto importedPorts = memoryCircuitPorts(*circuit);
    Simulator  simulator(circuit);
    const auto set = [&](const std::string& name, unsigned value) {
      EXPECT_EQ(simulator.setBus(importedPorts.at(name),
                                 valueFor(importedPorts.at(name), value)),
                Simulator::RunResult::Completed);
    };
    set("clk", 0);
    set("en", 1);
    set("a", 0);
    set("b", 0);
    set("clk", 1);
    EXPECT_EQ(importedPorts.at("q").getCurrentValue(), valueFor(width, 1));
    set("clk", 0);
    EXPECT_EQ(importedPorts.at("r").getCurrentValue(), valueFor(width, 1));
    set("en", 0);
    set("a", 7);
    set("b", 7);
    set("clk", 1);
    set("clk", 0);
    EXPECT_EQ(importedPorts.at("q").getCurrentValue(), valueFor(width, 1));
    EXPECT_EQ(importedPorts.at("r").getCurrentValue(), valueFor(width, 1));
    set("en", 1);
    set("clk", 1);
    EXPECT_EQ(importedPorts.at("q").getCurrentValue(), BusValue(width, State::UNKNOWN));
    set("clk", 0);
    EXPECT_EQ(importedPorts.at("r").getCurrentValue(), BusValue(width, State::UNKNOWN));
  }
}

TEST(YosysMemoryTest, ExactGeometrySurvivesImportHydrationElaborationAndExport)
{
  auto registry = ComponentRegistry::empty();
  registerAllComponents(registry);
  CircuitElaborator elaborator(registry);
  for (const bool writable : {false, true}) {
    for (const auto [width, depth] :
         std::array<std::pair<int, int>, 4>{{{1, 2}, {10, 3}, {8, 3}, {5, 1}}}) {
      SCOPED_TRACE(std::string(writable ? "RAM" : "ROM") + " width="
                   + std::to_string(width) + " depth=" + std::to_string(depth));
      const auto memory = std::make_shared<Memory>();
      memory->setProperty("type", std::string(writable ? "RAM" : "ROM"));
      memory->setProperty("readPorts", 2);
      memory->setProperty("binaryContents", std::string("packed"));
      MemoryImage::Bits bits(width * depth);
      for (std::size_t bit = 0; bit < bits.size(); bit += 3)
        bits.set(bit);
      memory->setMemoryImage(
          std::make_shared<const MemoryImage>(std::move(bits), width, depth));
      memory->setProperty("addressWidth", 5);
      const auto original = nlohmann::json::parse(
          SILICON::yosys::serialize(circuitWithBoundaryPorts(memory), "component_test"));
      auto       originalCopy = original;
      const auto parameters   = memoryCell(originalCopy)["parameters"];
      const auto imported     = SILICON::yosys::deserialize(
          SILICON::yosys::elaborateHierarchy(original.dump()), "component_test");
      SILICON::project::ProjectContext project;
      project.setDocuments({{"circuits/imported.json", imported.serialize()},
                            {"bin/packed", *memory->binaryContentsSnapshot()}});
      SILICON::project::ProjectCircuitResolver resolver(project, registry);
      const auto                               restored = resolver.resolve("imported");
      const auto runtime = elaborator.elaborate(restored.circuit).circuit;
      const auto clone   = findComponent<Memory>(*runtime);
      ASSERT_TRUE(clone);
      EXPECT_EQ(clone->getPropertyValue<int>("depthOverride"), depth);
      EXPECT_EQ(clone->memoryDepth(), depth);
      EXPECT_EQ(clone->inputBuses()[0].size(), 5);
      ASSERT_TRUE(clone->memoryImageSnapshot());
      EXPECT_EQ(clone->memoryImageSnapshot()->bits(),
                memory->memoryImageSnapshot()->bits());
      auto exported =
          nlohmann::json::parse(SILICON::yosys::serialize(*runtime, "component_test"));
      for (const auto key : {"WIDTH", "SIZE", "ABITS", "INIT", "RD_PORTS", "WR_PORTS"})
        EXPECT_EQ(memoryCell(exported)["parameters"][key], parameters[key]) << key;

      const auto invalidInputs = clone->inputBuses();
      auto       tooNarrow     = invalidInputs;
      tooNarrow[0].setSize(depth > 2 ? 1 : 0);
      clone->setInputs(tooNarrow);
      EXPECT_THROW((void)SILICON::yosys::serialize(*runtime, "component_test"),
                   std::runtime_error);
    }
  }
}

TEST(YosysMemoryTest, InitializationPoliciesRoundTripWithoutLosingUnknownBits)
{
  auto registry = ComponentRegistry::empty();
  registerAllComponents(registry);
  CircuitElaborator elaborator(registry);
  for (const bool writable : {false, true}) {
    for (const int policy : {0, 1, 2, 3}) {
      SCOPED_TRACE(std::string(writable ? "RAM" : "ROM")
                   + " policy=" + std::to_string(policy));
      const auto memory = std::make_shared<Memory>();
      memory->setProperty("type", std::string(writable ? "RAM" : "ROM"));
      memory->setGeometry(10, 5, 3);
      if (!writable && policy < 2) {
        memory->setBinaryDocument("empty",
                                  std::make_shared<const std::vector<std::uint8_t>>());
        if (policy == 0)
          memory->setProperty("padding", std::string(Memory::Unknown));
      } else if (policy == 1)
        memory->setProperty("initialization", std::string(Memory::Zero));
      else if (policy >= 2) {
        memory->setBinaryDocument("packed",
                                  std::make_shared<const std::vector<std::uint8_t>>(
                                      std::vector<std::uint8_t>{0xA5, 0x3C}));
        if (policy == 3)
          memory->setProperty("padding", std::string(Memory::Unknown));
      }
      auto json = nlohmann::json::parse(
          SILICON::yosys::serialize(circuitWithBoundaryPorts(memory), "component_test"));
      const auto originalParameters = memoryCell(json)["parameters"];
      const auto init               = originalParameters["INIT"].get<std::string>();
      if (policy == 0)
        EXPECT_EQ(init, std::string(30, 'x'));
      else if (policy == 1)
        EXPECT_EQ(init, std::string(30, '0'));
      else
        EXPECT_EQ(init, std::string(14, policy == 3 ? 'x' : '0') + "0011110010100101");
      auto restored = SILICON::yosys::deserialize(
          SILICON::yosys::elaborateHierarchy(json.dump()), "component_test");
      auto imported = findComponent<Memory>(restored);
      ASSERT_TRUE(imported);
      EXPECT_EQ(imported->addressWidth(), 5);
      EXPECT_EQ(imported->memoryDepth(), 3);
      if (policy == 3) {
        EXPECT_EQ(imported->memoryImageSnapshot()->knownBitCount(), 16);
        EXPECT_EQ(*imported->binaryContentsSnapshot(),
                  (std::vector<std::uint8_t>{0xA5, 0x3C}));
      }
      // Native serialization, hydration and elaboration must keep the same INIT.
      auto       saved       = Circuit::deserialize(restored.serialize(), registry);
      const auto savedMemory = findComponent<Memory>(saved);
      savedMemory->refreshBinaryContents(imported->binaryContentsSnapshot());
      const auto runtime = elaborator.elaborate(saved).circuit;
      auto       exported =
          nlohmann::json::parse(SILICON::yosys::serialize(*runtime, "component_test"));
      for (const auto key : {"WIDTH", "SIZE", "ABITS", "INIT"})
        EXPECT_EQ(memoryCell(exported)["parameters"][key], originalParameters[key])
            << key;
    }
  }
}

TEST(YosysMemoryTest, TaggedExportsPreserveDocumentLengthAndValidatePadding)
{
  for (const bool writable : {false, true}) {
    for (const auto padding : {Memory::Zero, Memory::Unknown}) {
      for (const auto& bytes :
           {std::vector<std::uint8_t>{}, std::vector<std::uint8_t>{0xA5, 0}}) {
        auto memory = std::make_shared<Memory>();
        memory->setProperty("type", std::string(writable ? "RAM" : "ROM"));
        memory->setGeometry(10, 3, 5);
        memory->setBinaryDocument(
            "short", std::make_shared<const std::vector<std::uint8_t>>(bytes));
        memory->setProperty("padding", std::string(padding));
        auto json = nlohmann::json::parse(
            SILICON::yosys::elaborateHierarchy(SILICON::yosys::serialize(
                circuitWithBoundaryPorts(memory), "component_test")));
        auto imported = findComponent<Memory>(
            SILICON::yosys::deserialize(json.dump(), "component_test"));
        ASSERT_TRUE(imported->binaryContentsSnapshot());
        EXPECT_EQ(*imported->binaryContentsSnapshot(), bytes);
        EXPECT_EQ(imported->memoryImageSnapshot()->knownBitCount(),
                  memory->memoryImageSnapshot()->knownBitCount());
        // Attribute length is authoritative only after all discarded bits are checked.
        auto malformed = json;
        memoryCell(malformed, "SILICON_MEMORY")["parameters"]["INIT"] =
            std::string(50, '1');
        EXPECT_THROW(
            (void)SILICON::yosys::deserialize(malformed.dump(), "component_test"),
            std::runtime_error);
        for (const auto& length :
             {nlohmann::json(8), nlohmann::json(-1), nlohmann::json("x")}) {
          malformed = json;
          memoryCell(malformed, "SILICON_MEMORY")["attributes"]["silicon_mem_bytes"] =
              length;
          EXPECT_THROW(
              (void)SILICON::yosys::deserialize(malformed.dump(), "component_test"),
              std::runtime_error);
        }
        if (padding == Memory::Unknown && !bytes.empty()) {
          malformed = json;
          memoryCell(malformed, "SILICON_MEMORY")["attributes"]["silicon_mem_bytes"] = 1;
          EXPECT_THROW(
              (void)SILICON::yosys::deserialize(malformed.dump(), "component_test"),
              std::runtime_error);
        }
      }
    }
  }
}

TEST(YosysMemoryTest, VerilogRoundTripsPreserveShortBinaryDocuments)
{
  for (const bool writable : {false, true}) {
    for (const auto& bytes :
         {std::vector<std::uint8_t>{}, std::vector<std::uint8_t>{0xA5, 0}}) {
      auto memory = std::make_shared<Memory>();
      memory->setProperty("type", std::string(writable ? "RAM" : "ROM"));
      memory->setGeometry(8, 3);
      memory->setBinaryDocument("short",
                                std::make_shared<const std::vector<std::uint8_t>>(bytes));
      const auto circuit  = circuitWithBoundaryPorts(memory);
      const auto source   = SILICON::verilog::write(circuit, "component_test");
      const auto restored = importVerilog(source, "component_test");
      const auto imported = findComponent<Memory>(restored);
      ASSERT_TRUE(imported);
      ASSERT_TRUE(imported->binaryContentsSnapshot());
      EXPECT_EQ(*imported->binaryContentsSnapshot(), bytes);
      EXPECT_EQ(imported->getPropertyValue<std::string>("binaryContents"), "short");
    }
  }
}

TEST(YosysMemoryTest, UntaggedImportsKeepIntentionalTrailingZeroBytes)
{
  auto memory = std::make_shared<Memory>();
  memory->setGeometry(8, 2);
  memory->setBinaryDocument("full", std::make_shared<const std::vector<std::uint8_t>>(
                                        std::vector<std::uint8_t>{0xA5, 0, 0, 0}));
  auto json = nlohmann::json::parse(SILICON::yosys::elaborateHierarchy(
      SILICON::yosys::serialize(circuitWithBoundaryPorts(memory), "component_test")));
  memoryCell(json, "SILICON_MEMORY")["attributes"] = nlohmann::json::object();
  const auto imported =
      findComponent<Memory>(SILICON::yosys::deserialize(json.dump(), "component_test"));
  ASSERT_TRUE(imported->binaryContentsSnapshot());
  EXPECT_EQ(*imported->binaryContentsSnapshot(),
            (std::vector<std::uint8_t>{0xA5, 0, 0, 0}));
}

TEST(YosysMemoryTest, InvalidInitializationCannotBeExportedAsUninitialized)
{
  for (const bool writable : {false, true}) {
    const auto memory = std::make_shared<Memory>();
    memory->setProperty("type", std::string(writable ? "RAM" : "ROM"));
    memory->setGeometry(10, 2, 3);
    memory->setBinaryDocument("packed", nullptr);
    EXPECT_THROW((void)exportComponent(memory), std::runtime_error);
    memory->refreshBinaryContents(std::make_shared<const std::vector<std::uint8_t>>(
        std::vector<std::uint8_t>{1, 2, 3, 4, 5}));
    EXPECT_THROW((void)exportComponent(memory), std::runtime_error);
    memory->refreshBinaryContents(std::make_shared<const std::vector<std::uint8_t>>(
        std::vector<std::uint8_t>{1, 2, 3, 0xC0}));
    EXPECT_THROW((void)exportComponent(memory), std::runtime_error);
  }
}

#endif
