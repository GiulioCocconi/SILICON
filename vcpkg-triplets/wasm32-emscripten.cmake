# Reuse the pinned vcpkg toolchain, including its propagation of triplet flags.
include("${VCPKG_ROOT_DIR}/triplets/community/wasm32-emscripten.cmake")

# C libraries such as libpng also need Wasm setjmp/longjmp. Mixing their
# JavaScript longjmp ABI with native Wasm exceptions fails at the final link.
set(VCPKG_C_FLAGS "-fwasm-exceptions -sSUPPORT_LONGJMP=wasm")
set(VCPKG_CXX_FLAGS "${VCPKG_C_FLAGS}")
set(VCPKG_LINKER_FLAGS "${VCPKG_C_FLAGS}")

if(PORT STREQUAL "qtbase")
    list(APPEND VCPKG_CMAKE_CONFIGURE_OPTIONS
        -DFEATURE_wasm_exceptions=ON
        -DFEATURE_exceptions=ON
    )
endif()
