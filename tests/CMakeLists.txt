#  Copyright (c) 2026. Giulio Cocconi
#
#  This program is free software: you can redistribute it and/or modify
#  it under the terms of the GNU General Public License as published by
#  the Free Software Foundation, either version 3 of the License, or
#  (at your option) any later version.
#
#  This program is distributed in the hope that it will be useful,
#  but WITHOUT ANY WARRANTY; without even the implied warranty of
#  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
#  GNU General Public License for more details.
#
#  You should have received a copy of the GNU General Public License
#  along with this program.  If not, see <http://www.gnu.org/licenses/>.
enable_testing()

add_executable(worksheet_parser_tests worksheetParser.cpp)
set_target_properties(worksheet_parser_tests PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
target_link_libraries(worksheet_parser_tests PRIVATE GTest::gtest_main silicon_worksheet)
target_compile_definitions(worksheet_parser_tests PRIVATE
        SILICON_WORKSHEET_SAMPLE="${resources_dir}/silicon_template.kikad_wks"
        QICAD_WORKSHEET_FIXTURE="${CMAKE_SOURCE_DIR}/vendor/libqicad/tests/full.kicad_wks")
gtest_discover_tests(worksheet_parser_tests DISCOVERY_MODE PRE_TEST)

add_executable(worksheet_renderer_tests worksheetRenderer.cpp)
set_target_properties(worksheet_renderer_tests PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
target_link_libraries(worksheet_renderer_tests PRIVATE GTest::gtest silicon_worksheet_qt)
target_compile_definitions(worksheet_renderer_tests PRIVATE
        SILICON_WORKSHEET_SAMPLE="${resources_dir}/silicon_template.kikad_wks")
gtest_discover_tests(worksheet_renderer_tests DISCOVERY_MODE PRE_TEST)

add_executable(project_pdf_tests projectPdf.cpp)
set_target_properties(project_pdf_tests PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
target_link_libraries(project_pdf_tests PRIVATE GTest::gtest silicon_ui silicon_worksheet_qt)
gtest_discover_tests(project_pdf_tests DISCOVERY_MODE PRE_TEST)

add_executable(logic_tests logic.cpp highImpedance.cpp)
add_executable(bus_value_tests busValue.cpp busValueAllocation.cpp busValueArithmetic.cpp busValueArithmeticHeader.cpp busValueNumericHeader.cpp packedBits.cpp)
add_executable(periodic_event_tests periodicEvents.cpp)
set_target_properties(periodic_event_tests PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
target_link_libraries(periodic_event_tests PRIVATE GTest::gtest_main silicon_core)
gtest_discover_tests(periodic_event_tests DISCOVERY_MODE PRE_TEST)
add_executable(register_tests register.cpp)
add_executable(memory_tests memory.cpp memoryStorage.cpp)
add_executable(arithmetic_tests arithmetic.cpp)
add_executable(multiplexer_tests multiplexer.cpp)
add_executable(utils_tests utils.cpp)
add_executable(num_formatting_tests num_formatting.cpp)
add_executable(libfst_tests fstlib.cpp)
add_executable(fstwrapper_tests fstWrapper.cpp)
add_executable(silicon_waveform_tests siliconWaveform.cpp)
add_executable(project_file_tests projectFile.cpp)
target_link_libraries(project_file_tests ZLIB::ZLIB ${SILICON_B64_TARGET})
add_executable(project_document_tests projectDocument.cpp)
add_executable(project_dependency_graph_tests circuitDependencyGraph.cpp)
add_executable(circuit_tests circuit.cpp)
add_executable(factory_tests factory.cpp)
add_executable(subcircuit_tests subcircuit.cpp)
add_executable(logger_tests logger.cpp)
add_executable(yosys_tests yosys_rom.cpp yosys_ram.cpp yosys_cells.cpp yosys_legalization.cpp yosys_netlist.cpp
        yosys_mux.cpp yosys_verilog.cpp yosys_tool.cpp yosys_technology.cpp)
add_executable(libavoid_tests libavoid.cpp boundaryIoPlacement.cpp)

foreach (target logic_tests bus_value_tests register_tests memory_tests arithmetic_tests multiplexer_tests utils_tests num_formatting_tests libfst_tests fstwrapper_tests silicon_waveform_tests project_file_tests project_document_tests project_dependency_graph_tests circuit_tests factory_tests subcircuit_tests logger_tests yosys_tests)
    set_target_properties(${target} PROPERTIES
            AUTOMOC OFF
            AUTOUIC OFF
            AUTORCC OFF)
    target_link_libraries(${target} GTest::gtest_main GTest::gtest silicon_core silicon_logging)
    gtest_discover_tests(${target} DISCOVERY_MODE PRE_TEST)
endforeach ()

find_program(SILICON_TEST_YOSYS_EXECUTABLE yosys)
if (SILICON_TEST_YOSYS_EXECUTABLE)
    target_compile_definitions(yosys_tests PRIVATE
            SILICON_TEST_YOSYS_EXECUTABLE="${SILICON_TEST_YOSYS_EXECUTABLE}"
            SILICON_TEST_YOSYS_RESOURCE_DIR="${SILICON_YOSYS_BUILD_RESOURCE_DIR}")
    if (TARGET silicon_yosys_plugin)
        target_compile_definitions(yosys_tests PRIVATE
                SILICON_TEST_YOSYS_PLUGIN_AVAILABLE=1
                SILICON_TEST_YOSYS_PLUGIN_PATH="${SILICON_YOSYS_PLUGIN_OUTPUT}")
    endif ()
endif ()

set_target_properties(libavoid_tests PROPERTIES
        AUTOMOC OFF
        AUTOUIC OFF
        AUTORCC OFF)
target_link_libraries(libavoid_tests PRIVATE GTest::gtest_main GTest::gtest silicon_ui avoid)
gtest_discover_tests(libavoid_tests DISCOVERY_MODE PRE_TEST)

add_executable(autoplacer_tests autoplacer.cpp)
target_link_libraries(autoplacer_tests PRIVATE GTest::gtest_main GTest::gtest
        silicon_ui)
gtest_discover_tests(autoplacer_tests DISCOVERY_MODE PRE_TEST
        PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

add_executable(simulation_speed_tests simulationSpeed.cpp)
target_link_libraries(simulation_speed_tests PRIVATE GTest::gtest_main GTest::gtest
        silicon_ui)
gtest_discover_tests(simulation_speed_tests DISCOVERY_MODE PRE_TEST
        PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

if (SILICON_BUILD_DOCUMENTATION)
    add_executable(component_docs_tests component_docs.cpp)
    target_link_libraries(component_docs_tests PRIVATE GTest::gtest
            silicon_documentation)
    gtest_discover_tests(component_docs_tests DISCOVERY_MODE PRE_TEST
            PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif ()

add_executable(property_panel_tests propertyPanel.cpp)
target_link_libraries(property_panel_tests PRIVATE GTest::gtest_main GTest::gtest silicon_ui)
gtest_discover_tests(property_panel_tests DISCOVERY_MODE PRE_TEST
        PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
