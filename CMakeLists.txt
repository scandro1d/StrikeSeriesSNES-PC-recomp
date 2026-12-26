cmake_minimum_required(VERSION 3.20)
project(StrikeCollection C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

set(SDL2_DIR_ROOT ${CMAKE_SOURCE_DIR}/third_party/SDL2)
set(GEN_DIR ${CMAKE_SOURCE_DIR}/gen CACHE PATH "Directory with recompiled sources")
file(GLOB GEN_SRC CONFIGURE_DEPENDS ${GEN_DIR}/*_gen_*.c ${GEN_DIR}/*_table.c)
list(APPEND GEN_SRC ${GEN_DIR}/interp.c)

# clang-cl (preferred) or plain MSVC cl
set(ST_CLANG OFF)
if(CMAKE_C_COMPILER_ID STREQUAL "Clang")
  set(ST_CLANG ON)
endif()
if(MSVC)
  add_compile_options(/utf-8 -D_CRT_SECURE_NO_WARNINGS)
  if(ST_CLANG)
    add_compile_options(-Wno-unused-parameter -Wno-sign-compare)
  endif()
endif()

# generated code (all three games): large and warning-heavy by nature
add_library(strike_gen STATIC ${GEN_SRC})
target_include_directories(strike_gen PRIVATE src)
if(ST_CLANG)
  target_compile_options(strike_gen PRIVATE -Wno-everything)
else()
  target_compile_options(strike_gen PRIVATE /W0 /bigobj)
endif()

set(CORE_SRC src/rt.c src/ppu.c src/spc.c src/games.c src/lookahead.c src/hud.c)

add_executable(StrikeCollection WIN32
  src/main.c src/config.c src/menu.c src/launcher.c src/uifont.c src/image.c src/video.c src/viewer.c src/input_map.c src/game_dll.c src/prepare.c ${CORE_SRC} src/app.rc)
target_include_directories(StrikeCollection PRIVATE src ${SDL2_DIR_ROOT}/include)
target_link_libraries(StrikeCollection PRIVATE strike_gen
  ${SDL2_DIR_ROOT}/lib/x64/SDL2.lib ${SDL2_DIR_ROOT}/lib/x64/SDL2main.lib opengl32 shell32 comdlg32 ole32 windowscodecs)
add_custom_command(TARGET StrikeCollection POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_if_different ${SDL2_DIR_ROOT}/lib/x64/SDL2.dll $<TARGET_FILE_DIR:StrikeCollection>)
