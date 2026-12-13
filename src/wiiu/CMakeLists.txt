# Wii U (Aroma) build. Configure with:
#   cmake -S src/wiiu -B build-wiiu \
#     -DCMAKE_TOOLCHAIN_FILE=$DEVKITPRO/cmake/WiiU.cmake
cmake_minimum_required(VERSION 3.13)
project(gmlrunner C)

set(CMAKE_C_STANDARD 99)

# Embed the synthetic fixture (built by tests/gen_fixture.py) as bytes.
find_program(PYTHON3 python3 REQUIRED)
set(FIXTURE_WIN ${CMAKE_BINARY_DIR}/fixture.win)
set(FIXTURE_H ${CMAKE_BINARY_DIR}/fixture_bin.h)
add_custom_command(
    OUTPUT ${FIXTURE_H}
    COMMAND ${PYTHON3} ${CMAKE_SOURCE_DIR}/../../tests/gen_fixture.py ${FIXTURE_WIN}
    COMMAND ${PYTHON3} ${CMAKE_SOURCE_DIR}/bin2h.py ${FIXTURE_WIN} ${FIXTURE_H} fixture_win
    DEPENDS ${CMAKE_SOURCE_DIR}/../../tests/gen_fixture.py ${CMAKE_SOURCE_DIR}/bin2h.py
    COMMENT "generating embedded fixture")

add_executable(gmlrunner
    main.c
    ${CMAKE_SOURCE_DIR}/../common/datawin.c
    ${CMAKE_SOURCE_DIR}/../common/gmlvm.c
    ${FIXTURE_H})
target_include_directories(gmlrunner PRIVATE ${CMAKE_BINARY_DIR})
target_link_libraries(gmlrunner wut m)

wut_create_rpx(gmlrunner)
wut_create_wuhb(gmlrunner NAME "GML Runner Self-Test" SHORTNAME "GML Self-Test")
