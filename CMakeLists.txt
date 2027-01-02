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

cmake_minimum_required(VERSION 3.31)

# Persistent version is updated by ci/semver.py. CI may override the full
# runtime version for snapshots without changing project metadata.
set(SILICON_VERSION "0.1.0-beta.6" CACHE STRING "Full SILICON version")
if (NOT SILICON_VERSION MATCHES "^([0-9]+)\\.([0-9]+)\\.([0-9]+)(-(alpha|beta|rc)\\.[0-9]+|-dev\\.[0-9a-f]+)?$")
    message(FATAL_ERROR "Invalid SILICON_VERSION: ${SILICON_VERSION}")
endif ()
set(SILICON_VERSION_CORE "${CMAKE_MATCH_1}.${CMAKE_MATCH_2}.${CMAKE_MATCH_3}")
set(SILICON_FULL_VERSION "${SILICON_VERSION}")

project("SILICON"
        VERSION ${SILICON_VERSION_CORE}
        LANGUAGES CXX)
set(SILICON_VERSION ${SILICON_FULL_VERSION})

include(GNUInstallDirs)
include(InstallRequiredSystemLibraries)
include(FetchContent)

if (NOT DEFINED CMAKE_ARCHIVE_OUTPUT_DIRECTORY)
    set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/lib")
endif ()
if (NOT DEFINED CMAKE_LIBRARY_OUTPUT_DIRECTORY)
    set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/lib")
endif ()
if (NOT DEFINED CMAKE_RUNTIME_OUTPUT_DIRECTORY)
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/bin")
endif ()
set(src_dir "${CMAKE_SOURCE_DIR}/src")
set(resources_dir "${CMAKE_SOURCE_DIR}/resources/app")
set(yosys_resources_dir "${CMAKE_SOURCE_DIR}/resources/yosys")

include_directories(${src_dir})

set(USING_NIX FALSE CACHE INTERNAL "Use native Nix dependencies")

if (APPLE)
    message(WARNING "Building on Apple devices is untested, things might break")
elseif (UNIX AND NOT EMSCRIPTEN)
    find_program(NIX_EXECUTABLE nix)

    if (NIX_EXECUTABLE)
        set(USING_NIX TRUE CACHE INTERNAL "Use native Nix dependencies" FORCE)
    endif ()

    if (USING_NIX AND NOT DEFINED ENV{IN_NIX_SHELL})
        message(WARNING "Nix detected, but not running inside a nix-shell/nix develop environment.")
    endif ()
elseif (MSVC)
    message(FATAL_ERROR "MSVC is not currently supported!")
endif ()

option(SILICON_USE_VCPKG "Bootstrap and use bundled vcpkg for dependencies (ignored for native Nix builds)" ON)

if (EMSCRIPTEN)
    set(BUILD_SHARED_LIBS OFF CACHE BOOL "Build static libraries for WebAssembly" FORCE)
    # Apply to every project library, including the bundled C dependencies.
    # The vcpkg WASM triplet uses the same exception and setjmp/longjmp ABI.
    add_compile_options(-fwasm-exceptions -sSUPPORT_LONGJMP=wasm)
    add_link_options(-fwasm-exceptions -sSUPPORT_LONGJMP=wasm)
endif ()


# Include our custom CMake modules
include(cmake/vcpkg.cmake)
include(cmake/windows.cmake)
include(cmake/resources.cmake)


set(COMMON_SOURCE_FILES
        ${src_dir}/utils/num_formatting.cpp
        ${src_dir}/core/wire.cpp
        ${src_dir}/core/state.cpp
        ${src_dir}/core/packedStorage.cpp
        ${src_dir}/core/busValueNumeric.cpp
        ${src_dir}/core/busValueArithmetic.cpp
        ${src_dir}/core/io.cpp
        ${src_dir}/core/gates.cpp
        ${src_dir}/core/flipflops.cpp
        ${src_dir}/core/register.cpp
        ${src_dir}/core/memory.cpp
        ${src_dir}/core/subcircuit.cpp
        ${src_dir}/core/circuitDocument.cpp
        ${src_dir}/core/projectCircuitResolver.cpp
        ${src_dir}/core/elaboration.cpp
        ${src_dir}/core/simulationSession.cpp
        ${src_dir}/core/component.cpp
        ${src_dir}/core/circuit.cpp
        ${src_dir}/core/projectDocument.cpp
        ${src_dir}/core/isaArchitecture.cpp
        ${src_dir}/core/projectContext.cpp
        ${src_dir}/core/simulator.cpp
        ${src_dir}/core/serialization/component_registry.cpp
        ${src_dir}/core/serialization/component_registration.cpp
        ${src_dir}/core/serialization/yosys/netlist.cpp
        ${src_dir}/core/serialization/yosys/deserialization.cpp
        ${src_dir}/core/serialization/yosys/components.cpp
        ${src_dir}/core/serialization/yosys/yosys_tool.cpp
        ${src_dir}/core/serialization/verilog.cpp
        ${src_dir}/core/serialization/document_conversion.cpp
        ${src_dir}/core/circuitDependencyGraph.cpp
        ${src_dir}/core/fstTraceWriter.cpp
        ${src_dir}/core/siliconWaveform.cpp
        ${src_dir}/core/siliconFst.cpp
        ${src_dir}/core/serialization/projectFile.cpp
        ${src_dir}/core/serialization/projectText.cpp
        ${src_dir}/core/fstWrapper.cpp)

set(EXTRA_COMPONENTS_SOURCE_FILES
        ${src_dir}/extraComponents/arithmetic.cpp
        ${src_dir}/extraComponents/multiplexer.cpp
        ${src_dir}/extraComponents/utils.cpp)

set(SILICON_STYLE_SOURCE_FILES
        ${src_dir}/ui/shell/theme.cpp
        ${src_dir}/ui/shell/icons.cpp
        ${src_dir}/ui/shell/style/siliconStyle.cpp)

set(UI_SOURCE_FILES
        ${src_dir}/ui/shell/logging/graphicalLogStream.cpp
        ${src_dir}/ui/shell/logging/logSideView.cpp
        ${src_dir}/ui/shell/fileDialogUtils.cpp
        ${src_dir}/ui/shell/inputDialogUtils.cpp
        ${src_dir}/ui/export/projectPdf.cpp
        ${src_dir}/ui/export/projectExportDialog.cpp
        ${src_dir}/ui/circuit/editor/componentSearchMatcher.cpp
        ${src_dir}/ui/circuit/editor/componentSearchBox.cpp
        ${src_dir}/ui/circuit/diagram/boundaryIoPlacement.cpp
        ${src_dir}/ui/circuit/diagram/ogdfCircuit.cpp
        ${src_dir}/ui/circuit/diagram/circuitAutoplacer.cpp
        ${src_dir}/ui/circuit/diagram/diagramView.cpp
        ${src_dir}/ui/circuit/diagram/scene/diagramScene.cpp
        ${src_dir}/ui/circuit/diagram/scene/diagramSceneSerializer.cpp
        ${src_dir}/ui/circuit/diagram/scene/diagramSceneSimulationController.cpp
        ${src_dir}/ui/circuit/diagram/graphicalWire.cpp
        ${src_dir}/ui/circuit/diagram/wireManager.cpp
        ${src_dir}/ui/circuit/diagram/localWireEditor.cpp
        ${src_dir}/ui/circuit/diagram/wireRouting.cpp
        ${src_dir}/ui/circuit/diagram/interactiveWireRouter.cpp
        ${src_dir}/ui/waveform/waveformViewer.cpp
        ${src_dir}/ui/circuit/diagram/graphicalComponent.cpp
        ${src_dir}/ui/circuit/diagram/graphicalItem.cpp
        ${src_dir}/ui/circuit/diagram/undoCommands.cpp
        ${src_dir}/ui/shell/aboutDialog.cpp
        ${src_dir}/ui/shell/siliconSettings.cpp
        ${src_dir}/ui/shell/settingsWindow.cpp
        ${src_dir}/ui/shell/simulationSpeedControl.cpp
        ${src_dir}/ui/circuit/components/graphicalLogicComponent.cpp
        ${src_dir}/ui/circuit/components/graphicalIO.cpp
        ${src_dir}/ui/circuit/components/graphicalGates.cpp
        ${src_dir}/ui/circuit/components/graphicalFlipFlops.cpp
        ${src_dir}/ui/circuit/components/graphicalRegister.cpp
        ${src_dir}/ui/circuit/components/graphicalMemory.cpp
        ${src_dir}/ui/circuit/components/memoryInspectorDialog.cpp
        ${src_dir}/ui/circuit/components/subcircuit/componentShapeEditor.cpp
        ${src_dir}/ui/circuit/components/subcircuit/graphicalSubcircuit.cpp
        ${src_dir}/ui/circuit/components/subcircuit/metadata.cpp
        ${src_dir}/ui/circuit/components/subcircuit/utils.cpp
        ${src_dir}/ui/circuit/components/graphicalArithmetic.cpp
        ${src_dir}/ui/circuit/components/graphicalMultiplexer.cpp
        ${src_dir}/ui/circuit/components/graphicalUtils.cpp
        ${src_dir}/ui/circuit/components/graphicalText.cpp
        ${src_dir}/ui/circuit/components/graphicalLink.cpp
        ${src_dir}/ui/circuit/editor/componentCatalogOverlay.cpp
        ${src_dir}/ui/documents/code/codeFilePresentation.cpp
        ${src_dir}/ui/documents/code/codeEditor.cpp
        ${src_dir}/ui/documents/code/codeFindBar.cpp
        ${src_dir}/ui/documents/code/codeSyntaxHighlighter.cpp
        ${src_dir}/ui/documents/code/indentationUtils.cpp
        ${src_dir}/ui/documents/code/syntax/verilog.cpp
        ${src_dir}/ui/documents/code/syntax/sisl.cpp
        ${src_dir}/ui/documents/binary/binaryEditor.cpp
        ${src_dir}/ui/project/projectTree.cpp
        ${src_dir}/ui/project/projectSession.cpp
        ${src_dir}/ui/project/projectDocumentPolicy.cpp
        ${src_dir}/ui/documents/architecture/architectureWorkspace.cpp
        ${src_dir}/ui/documents/architecture/architectureController.cpp
        ${src_dir}/ui/circuit/editor/circuitEditor.cpp
        ${src_dir}/ui/documents/documentEditors.cpp
        ${src_dir}/ui/documents/editorWorkspace.cpp
        ${src_dir}/ui/project/projectDocumentController.cpp
        ${src_dir}/ui/project/projectDocumentActions.cpp
        ${src_dir}/ui/project/projectArchitectureActions.cpp
        ${src_dir}/ui/project/projectDocumentConversion.cpp
        ${src_dir}/ui/shell/uiUtils.cpp
        ${src_dir}/ui/shell/windowActions.cpp
        ${src_dir}/ui/shell/windowActionsSettings.cpp
        ${src_dir}/ui/waveform/waveformController.cpp
        ${src_dir}/ui/project/projectFileController.cpp
        ${src_dir}/ui/circuit/editor/diagramInteractionController.cpp
        ${src_dir}/ui/shell/siliconWindowInteraction.cpp
        ${src_dir}/ui/documents/architecture/sislVisualizer.cpp
        ${src_dir}/ui/circuit/editor/propertyPanel.cpp
        ${src_dir}/ui/shell/siliconWindow.cpp
        ${src_dir}/ui/serialization/gui_component_factory.cpp
        ${src_dir}/ui/serialization/gui_component_registration.cpp
        ${src_dir}/ui/serialization/document_conversion.cpp)

set(CMAKE_COLOR_DIAGNOSTICS ON)

set(CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG} -O0")
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)

option(SILICON_ENABLE_SANITIZERS "Enable address and undefined behavior sanitizers" OFF)
option(SILICON_BUILD_TESTS "Build silicon tests" ON)
option(SILICON_BUILD_BENCHMARKS "Build standalone silicon performance benchmarks" ON)
option(SILICON_BUILD_DOCUMENTATION "Enable native component reference and user documentation targets" OFF)

add_compile_definitions(
        SILICON_VERSION_MAJOR=${PROJECT_VERSION_MAJOR}
        SILICON_VERSION_MINOR=${PROJECT_VERSION_MINOR}
        SILICON_VERSION_PATCH=${PROJECT_VERSION_PATCH}
        SILICON_VERSION="${SILICON_VERSION}"
        SILICON_DEBUG=$<CONFIG:Debug>
)

# Export compile_commands.json
set(CMAKE_EXPORT_COMPILE_COMMANDS ON CACHE BOOL "Export compile_commands.json")

if (CMAKE_EXPORT_COMPILE_COMMANDS)
    set(CMAKE_CXX_STANDARD_INCLUDE_DIRECTORIES
            ${CMAKE_CXX_IMPLICIT_INCLUDE_DIRECTORIES})
endif ()

if (MSVC)
    add_compile_options(/W4 /permissive-)
elseif (UNIX)
    add_compile_options(-Wall -Wextra -Wno-unused-parameter -Wno-return-type -pedantic)
elseif (WIN32 AND MINGW)
    add_compile_options(-Wall -Wextra -Wno-unused-parameter)
endif ()

# GCC can speculatively devirtualize unrelated std::shared_ptr control
# blocks and report false -Warray-bounds diagnostics (GCC PR 122197), that get
# promoted to errors.
if (CMAKE_CXX_COMPILER_ID STREQUAL "GNU"
    AND CMAKE_CXX_COMPILER_VERSION VERSION_GREATER_EQUAL 16
    AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 16.2)
    add_compile_options(-Wno-error=array-bounds)
endif ()

# GCC can report false -Wmaybe-uninitialized diagnostics from libstdc++'s
# std::regex implementation when AddressSanitizer is enabled (GCC PR 105616).
# Keep -Werror enabled for the rest of silicon_core and relax only this warning
# for the regex-heavy translation unit.
if (CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND SILICON_ENABLE_SANITIZERS)
    set_source_files_properties(
	    ${src_dir}/ui/documents/code/syntax/sisl.cpp
            ${src_dir}/ui/documents/code/syntax/verilog.cpp
            PROPERTIES COMPILE_OPTIONS -Wno-error=maybe-uninitialized)
endif ()

# GCC 15+ reports false positives in boost::multiprecision headers
# (aggressive-loop-optimizations and array-bounds) when using -O3.
# These are triggered by translation units that use Boost.Multiprecision cpp_int.
if (CMAKE_CXX_COMPILER_ID STREQUAL "GNU"
    AND CMAKE_CXX_COMPILER_VERSION VERSION_GREATER_EQUAL 15)
    set_source_files_properties(
            ${src_dir}/utils/num_formatting.cpp
            ${src_dir}/core/busValueNumeric.cpp
            ${src_dir}/ui/documents/architecture/sislVisualizer.cpp
            PROPERTIES COMPILE_OPTIONS -Wno-error=aggressive-loop-optimizations\;-Wno-error=array-bounds)
    # The extracted conversions also trigger GCC's cpp_int resize false positive.
    set_property(SOURCE ${src_dir}/core/busValueNumeric.cpp APPEND
            PROPERTY COMPILE_OPTIONS -Wno-error=stringop-overflow)
endif ()

# Emscripten gives a false positive when using EM_ASM constructs (they aren't C++)
if (EMSCRIPTEN)
    set_source_files_properties(
	    ${src_dir}/ui/shell/windowActionsSettings.cpp
            PROPERTIES COMPILE_OPTIONS -Wno-dollar-in-identifier-extension)
endif ()

if (UNIX AND NOT APPLE AND NOT EMSCRIPTEN AND SILICON_ENABLE_SANITIZERS)
    add_compile_options(-fsanitize=address -fsanitize=undefined)
    add_link_options(-fsanitize=address -fsanitize=undefined)
endif ()


set(SILICON_BOOST_COMPONENTS graph log log_setup thread)
if (NOT EMSCRIPTEN)
    list(APPEND SILICON_BOOST_COMPONENTS process)
endif ()
find_package(Boost REQUIRED COMPONENTS ${SILICON_BOOST_COMPONENTS})
find_package(nlohmann_json REQUIRED)
find_package(tomlplusplus REQUIRED)
find_package(libzip CONFIG REQUIRED)
find_package(ZLIB REQUIRED)
find_package(ogdf CONFIG REQUIRED)
find_package(Sisl 0.1 CONFIG REQUIRED)

find_package(unofficial-b64 CONFIG QUIET)
if (TARGET unofficial::b64::b64)
    set(SILICON_B64_TARGET unofficial::b64::b64)
else ()
    find_path(B64_INCLUDE_DIR NAMES b64/cencode.h REQUIRED)
    find_library(B64_LIBRARY NAMES b64 REQUIRED)
    add_library(silicon_b64 UNKNOWN IMPORTED)
    set_target_properties(silicon_b64 PROPERTIES
            IMPORTED_LOCATION "${B64_LIBRARY}"
            INTERFACE_INCLUDE_DIRECTORIES "${B64_INCLUDE_DIR}")
    set(SILICON_B64_TARGET silicon_b64)
endif ()

if (TARGET libzip::zip)
    set(SILICON_LIBZIP_TARGET libzip::zip)
elseif (TARGET zip)
    set(SILICON_LIBZIP_TARGET zip)
else ()
    message(FATAL_ERROR "libzip was found, but no supported CMake target is available")
endif ()

add_subdirectory(vendor/libfst)
add_subdirectory(vendor/libavoid)

add_library(silicon_logging STATIC
        ${src_dir}/logging/logger.cpp)

target_compile_options(silicon_logging PRIVATE -Werror)

target_link_libraries(silicon_logging
        PUBLIC
        Boost::log
        Boost::log_setup
        Boost::thread)

add_library(silicon_core STATIC
        ${COMMON_SOURCE_FILES}
        ${EXTRA_COMPONENTS_SOURCE_FILES})

target_compile_options(silicon_core PRIVATE -Werror)

if (NOT EMSCRIPTEN)
    find_program(SILICON_YOSYS_CONFIG_EXECUTABLE yosys-config)
    find_package(Python3 QUIET COMPONENTS Interpreter)
    if (SILICON_YOSYS_CONFIG_EXECUTABLE AND Python3_Interpreter_FOUND)
        set(SILICON_YOSYS_PMGEN_OUTPUT
                "${CMAKE_CURRENT_BINARY_DIR}/yosys/silicon_import_pm.h")
        set(SILICON_YOSYS_PLUGIN_OUTPUT
                "${CMAKE_CURRENT_BINARY_DIR}/yosys/silicon_bmux_case${CMAKE_SHARED_LIBRARY_SUFFIX}")
        add_custom_command(
                OUTPUT "${SILICON_YOSYS_PMGEN_OUTPUT}"
                COMMAND "${CMAKE_COMMAND}" -E make_directory
                        "${CMAKE_CURRENT_BINARY_DIR}/yosys"
                COMMAND "${Python3_EXECUTABLE}"
                        "${CMAKE_SOURCE_DIR}/vendor/yosys/pmgen.py"
                        -p silicon_import
                        -o "${SILICON_YOSYS_PMGEN_OUTPUT}"
                        "${CMAKE_SOURCE_DIR}/tools/yosys/silicon_import.pmg"
                DEPENDS
                        "${CMAKE_SOURCE_DIR}/vendor/yosys/pmgen.py"
                        "${CMAKE_SOURCE_DIR}/tools/yosys/silicon_import.pmg"
                VERBATIM)
        add_custom_command(
                OUTPUT "${SILICON_YOSYS_PLUGIN_OUTPUT}"
                COMMAND "${SILICON_YOSYS_CONFIG_EXECUTABLE}" --build
                        "${SILICON_YOSYS_PLUGIN_OUTPUT}"
                        "${CMAKE_SOURCE_DIR}/tools/yosys/silicon_import.cpp"
                        "${CMAKE_SOURCE_DIR}/tools/yosys/silicon_legalize.cpp"
                        "${CMAKE_SOURCE_DIR}/tools/yosys/silicon_structure.cpp"
                        "${CMAKE_SOURCE_DIR}/tools/yosys/silicon_bmux_case.cpp"
                        "-I${CMAKE_CURRENT_BINARY_DIR}/yosys"
                DEPENDS
                        "${SILICON_YOSYS_PMGEN_OUTPUT}"
                        "${CMAKE_SOURCE_DIR}/tools/yosys/silicon_import.cpp"
                        "${CMAKE_SOURCE_DIR}/tools/yosys/silicon_legalize.cpp"
                        "${CMAKE_SOURCE_DIR}/tools/yosys/silicon_structure.cpp"
                        "${CMAKE_SOURCE_DIR}/tools/yosys/silicon_bmux_case.cpp"
                VERBATIM)
        add_custom_target(silicon_yosys_plugin ALL
                DEPENDS "${SILICON_YOSYS_PLUGIN_OUTPUT}")
        add_dependencies(silicon_core silicon_yosys_plugin)
    elseif (SILICON_YOSYS_CONFIG_EXECUTABLE)
        message(WARNING
                "Python 3 was not found; the SILICON Yosys plugin will not be built")
    else ()
        message(WARNING
                "yosys-config was not found; the SILICON Yosys plugin will not be built")
    endif ()
endif ()

file(TO_CMAKE_PATH "${yosys_resources_dir}" SILICON_YOSYS_BUILD_RESOURCE_DIR)
file(TO_CMAKE_PATH "${CMAKE_INSTALL_FULL_DATADIR}/silicon/yosys"
        SILICON_YOSYS_INSTALL_RESOURCE_DIR)
file(RELATIVE_PATH SILICON_YOSYS_INSTALL_RELATIVE_RESOURCE_DIR
        "${CMAKE_INSTALL_FULL_BINDIR}" "${SILICON_YOSYS_INSTALL_RESOURCE_DIR}")
target_compile_definitions(silicon_core PRIVATE
        SILICON_YOSYS_BUILD_RESOURCE_DIR="${SILICON_YOSYS_BUILD_RESOURCE_DIR}"
        SILICON_YOSYS_INSTALL_RESOURCE_DIR="${SILICON_YOSYS_INSTALL_RESOURCE_DIR}"
        SILICON_YOSYS_INSTALL_RELATIVE_RESOURCE_DIR="${SILICON_YOSYS_INSTALL_RELATIVE_RESOURCE_DIR}")

if (TARGET silicon_yosys_plugin)
    file(TO_CMAKE_PATH "${SILICON_YOSYS_PLUGIN_OUTPUT}"
            SILICON_YOSYS_BUILD_PLUGIN)
    file(TO_CMAKE_PATH
            "${CMAKE_INSTALL_FULL_LIBDIR}/silicon/yosys/silicon_bmux_case${CMAKE_SHARED_LIBRARY_SUFFIX}"
            SILICON_YOSYS_INSTALL_PLUGIN)
    file(RELATIVE_PATH SILICON_YOSYS_INSTALL_RELATIVE_PLUGIN
            "${CMAKE_INSTALL_FULL_BINDIR}" "${SILICON_YOSYS_INSTALL_PLUGIN}")
    target_compile_definitions(silicon_core PRIVATE
            SILICON_YOSYS_BUILD_PLUGIN="${SILICON_YOSYS_BUILD_PLUGIN}"
            SILICON_YOSYS_INSTALL_PLUGIN="${SILICON_YOSYS_INSTALL_PLUGIN}"
            SILICON_YOSYS_INSTALL_RELATIVE_PLUGIN="${SILICON_YOSYS_INSTALL_RELATIVE_PLUGIN}")
endif ()

target_link_libraries(silicon_core
        PUBLIC
        fst
        Boost::headers
        Boost::graph
        silicon_logging
        Sisl::Sisl
        nlohmann_json
        ${SILICON_LIBZIP_TARGET}
        PRIVATE ZLIB::ZLIB ${SILICON_B64_TARGET})

if (NOT EMSCRIPTEN)
    target_sources(silicon_core PRIVATE ${src_dir}/core/serialization/zipArchive.cpp)
    target_link_libraries(silicon_core PRIVATE Boost::process)
endif ()

if ((CMAKE_CXX_COMPILER_ID MATCHES "Clang") OR EMSCRIPTEN)
    # Some view/ranges features are not yet implemented in clang libc++
    # https://en.cppreference.com/w/cpp/compiler_support/23.html

    if (NOT USING_NIX)
        FetchContent_Declare(
                Range-v3
                GIT_REPOSITORY "https://github.com/ericniebler/range-v3"
        )

        # Ignore deprecation warnings
        # see https://github.com/ericniebler/range-v3/pull/1859
        add_compile_definitions(RANGES_DISABLE_DEPRECATED_WARNINGS)

        fetchcontent_makeavailable(Range-v3)
    else ()
        find_package(range-v3 REQUIRED)
    endif()

    target_link_libraries(silicon_core PUBLIC range-v3)
endif ()

find_package(Qt6 REQUIRED COMPONENTS Widgets SvgWidgets)
if (NOT EMSCRIPTEN)
    find_package(Qt6 REQUIRED COMPONENTS Network)
endif ()
if (UNIX AND NOT APPLE AND NOT EMSCRIPTEN)
    find_package(Fontconfig QUIET)
endif ()
qt_standard_project_setup()

add_subdirectory(vendor/libqicad)
add_library(silicon_worksheet_qt STATIC ${src_dir}/ui/export/worksheetRenderer.cpp)
set_target_properties(silicon_worksheet_qt PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
target_link_libraries(silicon_worksheet_qt PUBLIC silicon_worksheet Qt6::Gui)
target_include_directories(silicon_worksheet_qt PUBLIC "${src_dir}")

add_library(silicon_style STATIC ${SILICON_STYLE_SOURCE_FILES})
target_link_libraries(silicon_style PUBLIC Qt6::Widgets Qt6::SvgWidgets)
target_compile_options(silicon_style PRIVATE -Werror)

if (SILICON_USE_VCPKG AND NOT USING_NIX)
  find_package(JKQTMathText6 CONFIG REQUIRED)
else ()
  find_package(JKQTPlotter6 CONFIG REQUIRED)
endif()

add_library(silicon_ui STATIC ${UI_SOURCE_FILES})
if (NOT EMSCRIPTEN)
    # GitHub release paired with this SILICON version.
    set(SILICON_OSS_CAD_SUITE_VERSION "release-2027-01-02")
    set(oss_cad_suite_installer ${src_dir}/ui/shell/ossCadSuiteInstaller.cpp)
    set_source_files_properties(${oss_cad_suite_installer} PROPERTIES
            COMPILE_DEFINITIONS SILICON_OSS_CAD_SUITE_VERSION="${SILICON_OSS_CAD_SUITE_VERSION}")
    target_sources(silicon_ui PRIVATE ${oss_cad_suite_installer})
    target_link_libraries(silicon_ui PRIVATE Qt6::Network)
endif ()
set_target_properties(silicon_ui PROPERTIES AUTOMOC ON AUTOUIC ON AUTORCC ON)
target_compile_options(silicon_ui PRIVATE -Werror)
target_include_directories(silicon_ui PUBLIC "${src_dir}")
target_link_libraries(silicon_ui
        PUBLIC silicon_core silicon_style Qt6::Widgets Qt6::SvgWidgets avoid
        PRIVATE OGDF JKQTPlotter6::JKQTMathText6 silicon_worksheet_qt)

# Qt propagates static-library resource objects to each consuming executable.
# https://doc.qt.io/qt-6/qt-add-resources.html
add_silicon_resources(silicon_ui)

if (SILICON_BUILD_DOCUMENTATION)
    if (CMAKE_CROSSCOMPILING)
        message(FATAL_ERROR "Documentation generation requires a native build. Use nix develop .#webpage.")
    endif ()
    include(cmake/documentation.cmake)
endif ()

qt_add_executable(SILICON
        ${src_dir}/main.cpp)

if (WIN32)
    set(app_resource_windows "${resources_dir}/windows_resources.rc")
    set(app_manifest_windows "${CMAKE_CURRENT_BINARY_DIR}/silicon.manifest")
    configure_file("${resources_dir}/silicon.manifest.in" "${app_manifest_windows}" @ONLY)
    target_sources(SILICON PRIVATE "${app_resource_windows}")
    set_property(SOURCE "${app_resource_windows}" APPEND PROPERTY
            INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}")
    set_property(SOURCE "${app_resource_windows}" APPEND PROPERTY
            OBJECT_DEPENDS "${app_manifest_windows}")
endif ()

target_compile_options(SILICON PRIVATE -Werror)
target_link_libraries(SILICON PRIVATE silicon_ui)

if (UNIX AND NOT APPLE AND NOT EMSCRIPTEN AND SILICON_ENABLE_SANITIZERS)
    target_compile_definitions(SILICON PRIVATE SILICON_HAS_SANITIZERS=1)
endif ()

if (TARGET Fontconfig::Fontconfig)
    target_link_libraries(SILICON PRIVATE Fontconfig::Fontconfig)
    target_compile_definitions(SILICON PRIVATE SILICON_HAS_FONTCONFIG=1)
endif ()

set_target_properties(SILICON PROPERTIES
        # Spawn a console windows (on Windows) only when in debug mode

        WIN32_EXECUTABLE $<CONFIG:Release>)
if (EMSCRIPTEN)
    # vcpkg's relocatable Qt cannot derive a prefix from a browser executable.
    # Register qt.conf before QApplication starts and use the virtual FS root.
    qt_add_resources(SILICON "wasm_qt_conf"
        PREFIX "/qt/etc"
        BASE "${resources_dir}/wasm"
        FILES "${resources_dir}/wasm/qt.conf"
    )
    target_link_options(SILICON PRIVATE
        # main() returns to the browser; Qt and SILICON remain alive there.
        # Do not add --emrun: Emscripten 4.0.7 rejects it with EXIT_RUNTIME=0.
        -sEXIT_RUNTIME=0
    )
endif ()

win_deploy_qt(SILICON)

if (SILICON_BUILD_TESTS AND NOT EMSCRIPTEN)
    include(GoogleTest)
    find_package(GTest REQUIRED)

    if (WIN32)
        set(GTEST_LINKED_AS_SHARED_LIBRARY ON)
    endif ()

    add_subdirectory("${CMAKE_SOURCE_DIR}/tests")
    enable_testing()
endif ()

if (SILICON_BUILD_BENCHMARKS AND NOT EMSCRIPTEN)
    add_subdirectory("${CMAKE_SOURCE_DIR}/benchmarks")
endif ()

install(TARGETS SILICON
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
        LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
        ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
)

install_windows_runtime(SILICON)

install(DIRECTORY "${yosys_resources_dir}/"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/silicon/yosys")

if (TARGET silicon_yosys_plugin)
    install(FILES "${SILICON_YOSYS_PLUGIN_OUTPUT}"
            DESTINATION "${CMAKE_INSTALL_LIBDIR}/silicon/yosys")
endif ()
