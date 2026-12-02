cmake_minimum_required(VERSION 3.18)
project(CubiomesNative LANGUAGES C)

if(MSVC)
    message(FATAL_ERROR "This cubiomes fork requires a GNU-compatible C compiler. Use MinGW-w64 GCC with Ninja.")
endif()

set(CUBIOMES "${CMAKE_CURRENT_SOURCE_DIR}/../../cubiomes")
if(NOT EXISTS "${CUBIOMES}/generator.c")
    message(FATAL_ERROR "Initialize the cubiomes submodule before building the viewer.")
endif()

set(GENERATED "${CMAKE_CURRENT_BINARY_DIR}/generator")
configure_file("${CUBIOMES}/biomenoise.c" "${GENERATED}/biomenoise.c" COPYONLY)
# The vendored 26.2 table has two invalid child offsets at nodes 8533 and
# 8540. In the preorder layout their six leaf children start at 8534/8541.
# Match complete words so later upstream revisions can supply their own fix.
set(TABLE_262 "${CUBIOMES}/tables/btree262.h")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${TABLE_262}")
file(READ "${TABLE_262}" table_text)
string(REPLACE "0x26266A8C8259140D" "0x21566A8C8259140D" table_text "${table_text}")
string(REPLACE "0x262D3F8C83591A0D" "0x215D3F8C83591A0D" table_text "${table_text}")
file(MAKE_DIRECTORY "${GENERATED}/tables")
file(CONFIGURE OUTPUT "${GENERATED}/tables/btree262.h" CONTENT "${table_text}" @ONLY)

add_library(CubiomesNative SHARED
    viewer.c
    biome_table.c
    ${CUBIOMES}/noise.c
    ${CUBIOMES}/biomes.c
    ${CUBIOMES}/layers.c
    ${GENERATED}/biomenoise.c
    ${CUBIOMES}/generator.c
    ${CUBIOMES}/finders.c
    ${CUBIOMES}/terrainnoise.c
    ${CUBIOMES}/carver.c
    ${CUBIOMES}/util.c
    ${CUBIOMES}/features/abandoned_camp.c
    ${CUBIOMES}/features/end_city.c
    ${CUBIOMES}/features/fortress.c
    ${CUBIOMES}/features/stronghold.c)
target_include_directories(CubiomesNative PRIVATE "${CUBIOMES}")
target_compile_features(CubiomesNative PRIVATE c_std_11)
target_compile_definitions(CubiomesNative PRIVATE CV_BUILD_DLL)
target_compile_options(CubiomesNative PRIVATE -fwrapv)
target_link_libraries(CubiomesNative PRIVATE m)
set_target_properties(CubiomesNative PROPERTIES PREFIX "" C_VISIBILITY_PRESET hidden)
if(MINGW)
    target_link_options(CubiomesNative PRIVATE -static-libgcc)
endif()

option(CV_BUILD_TESTS "Build checks for the managed/native interface and custom biome rules" OFF)
if(CV_BUILD_TESTS)
    enable_testing()
    add_executable(viewer_checks tests.c)
    target_include_directories(viewer_checks PRIVATE "${GENERATED}" "${CUBIOMES}")
    target_link_libraries(viewer_checks PRIVATE CubiomesNative)
    add_test(NAME viewer_checks COMMAND viewer_checks)
endif()
