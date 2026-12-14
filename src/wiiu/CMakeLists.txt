# Wii U (Aroma) build. Configure with:
#   cmake -S src/wiiu -B build-wiiu \
#     -DCMAKE_TOOLCHAIN_FILE=$DEVKITPRO/cmake/WiiU.cmake
cmake_minimum_required(VERSION 3.13)
project(gmlrunner C)

set(CMAKE_C_STANDARD 99)

# Embed the synthetic fixture (built by tests/gen_fixture.py) as bytes.
find_program(PYTHON3 python3 REQUIRED)
function(embed_fixture name)
    set(out_win "${CMAKE_CURRENT_BINARY_DIR}/${name}.win")
    set(out_h "${CMAKE_CURRENT_BINARY_DIR}/${name}_bin.h")
    add_custom_command(
        OUTPUT "${out_h}"
        COMMAND "${PYTHON3}" "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/gen_fixture.py" "${out_win}" ${ARGN}
        COMMAND "${PYTHON3}" "${CMAKE_CURRENT_SOURCE_DIR}/bin2h.py" "${out_win}" "${out_h}" "${name}_win"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/gen_fixture.py" "${CMAKE_CURRENT_SOURCE_DIR}/bin2h.py"
        COMMENT "Generating embedded ${name}"
        VERBATIM)
endfunction()
embed_fixture(fixture)
embed_fixture(fixture_v16 --v16)
embed_fixture(fixture_startup --startup)
embed_fixture(fixture_v16linked --v16linked)
embed_fixture(fixture_scene --scene)

add_executable(gmlrunner
    main.c
    ${CMAKE_SOURCE_DIR}/../common/datawin.c
    ${CMAKE_SOURCE_DIR}/../common/gmlvm.c
    ${CMAKE_SOURCE_DIR}/../common/startup.c
    ${CMAKE_SOURCE_DIR}/../common/scene.c
    ${CMAKE_SOURCE_DIR}/../common/png.c
    ${CMAKE_SOURCE_DIR}/../common/diag.c
    ${CMAKE_CURRENT_BINARY_DIR}/fixture_bin.h
    ${CMAKE_CURRENT_BINARY_DIR}/fixture_v16_bin.h
    ${CMAKE_CURRENT_BINARY_DIR}/fixture_startup_bin.h
    ${CMAKE_CURRENT_BINARY_DIR}/fixture_v16linked_bin.h
    ${CMAKE_CURRENT_BINARY_DIR}/fixture_scene_bin.h)
target_include_directories(gmlrunner PRIVATE ${CMAKE_BINARY_DIR} $ENV{DEVKITPRO}/portlibs/ppc/include $ENV{DEVKITPRO}/portlibs/wiiu/include)
target_link_libraries(gmlrunner wut m z)

wut_create_rpx(gmlrunner)
wut_create_wuhb(gmlrunner NAME "GML Runner Self-Test" SHORTNAME "GML Self-Test")
