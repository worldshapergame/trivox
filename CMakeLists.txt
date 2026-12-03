cmake_minimum_required(VERSION 3.16)
project(Trivox C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_STANDARD 11)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

option(TRIVOX_TESTS "Build unit tests" ON)

# ---------------------------------------------------------------- SDL3
set(SDL_SHARED OFF CACHE BOOL "" FORCE)
set(SDL_STATIC ON CACHE BOOL "" FORCE)
set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
set(SDL_TESTS OFF CACHE BOOL "" FORCE)
set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SDL_INSTALL OFF CACHE BOOL "" FORCE)
set(SDL_AUDIO ON CACHE BOOL "" FORCE)
set(SDL_CAMERA OFF CACHE BOOL "" FORCE)
set(SDL_GPU OFF CACHE BOOL "" FORCE)
set(SDL_RENDER OFF CACHE BOOL "" FORCE)
set(SDL_HAPTIC OFF CACHE BOOL "" FORCE)
set(SDL_SENSOR OFF CACHE BOOL "" FORCE)
set(SDL_POWER OFF CACHE BOOL "" FORCE)
set(SDL_VULKAN OFF CACHE BOOL "" FORCE)
set(SDL_HIDAPI OFF CACHE BOOL "" FORCE)
set(SDL_JOYSTICK ON CACHE BOOL "" FORCE)
set(SDL_DIALOG ON CACHE BOOL "" FORCE)
set(SDL_X11_XTEST OFF CACHE BOOL "" FORCE)
add_subdirectory(third_party/SDL3 EXCLUDE_FROM_ALL)

# ---------------------------------------------------------------- Lua 5.4
file(GLOB LUA_SRC third_party/lua/*.c)
add_library(lua54 STATIC ${LUA_SRC})
target_include_directories(lua54 PUBLIC third_party/lua)
if(UNIX AND NOT ANDROID)
  target_compile_definitions(lua54 PRIVATE LUA_USE_POSIX)
endif()

# ---------------------------------------------------------------- miniz, kcp
add_library(miniz STATIC third_party/miniz/miniz.c third_party/miniz/miniz_tdef.c
  third_party/miniz/miniz_tinfl.c third_party/miniz/miniz_zip.c)
target_include_directories(miniz PUBLIC third_party/miniz)
add_library(kcp STATIC third_party/kcp/ikcp.c)
target_include_directories(kcp PUBLIC third_party/kcp)

# ---------------------------------------------------------------- libjuice
set(NO_SERVER ON CACHE BOOL "" FORCE)
set(NO_TESTS ON CACHE BOOL "" FORCE)
set(NO_EXPORT_HEADER ON CACHE BOOL "" FORCE)
add_subdirectory(third_party/libjuice EXCLUDE_FROM_ALL)

# ---------------------------------------------------------------- embedded data (base mod)
file(GLOB_RECURSE BASE_DATA CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/data/*)
set(EMBED_CPP ${CMAKE_BINARY_DIR}/embedded_data.cpp)
add_custom_command(
  OUTPUT ${EMBED_CPP}
  COMMAND ${CMAKE_COMMAND} -DSRC_DIR=${CMAKE_SOURCE_DIR}/data -DOUT=${EMBED_CPP} -P ${CMAKE_SOURCE_DIR}/cmake/embed.cmake
  DEPENDS ${BASE_DATA} ${CMAKE_SOURCE_DIR}/cmake/embed.cmake
  COMMENT "Embedding base mod data")

# ---------------------------------------------------------------- engine
file(GLOB_RECURSE ENGINE_SRC CONFIGURE_DEPENDS src/*.cpp)
list(FILTER ENGINE_SRC EXCLUDE REGEX ".*/src/main\\.cpp$")
add_library(engine STATIC ${ENGINE_SRC} ${EMBED_CPP})
target_include_directories(engine PUBLIC src third_party/stb third_party/font8x8 third_party/libjuice/include)
target_link_libraries(engine PUBLIC SDL3::SDL3-static lua54 miniz kcp juice-static)
target_compile_definitions(engine PUBLIC JUICE_STATIC)
if(MSVC)
  target_compile_options(engine PRIVATE /fp:precise /W3)
else()
  # determinism: no fused multiply-add contraction, no fast-math
  target_compile_options(engine PUBLIC -ffp-contract=off -fno-fast-math)
  target_compile_options(engine PRIVATE -Wall -Wno-unused-function -Wno-missing-braces)
endif()
if(WIN32)
  target_link_libraries(engine PUBLIC ws2_32 bcrypt)
endif()
if(ANDROID)
  target_link_libraries(engine PUBLIC GLESv3 EGL log android)
endif()

if(ANDROID)
  add_library(main SHARED src/main.cpp)
  target_link_libraries(main PRIVATE engine)
else()
  if(WIN32)
    add_executable(trivox WIN32 src/main.cpp res/trivox.rc)  # the four-elements icon on the .exe
  else()
    add_executable(trivox src/main.cpp)
  endif()
  target_link_libraries(trivox PRIVATE engine)
  if(MINGW)
    target_link_options(trivox PRIVATE -static -static-libgcc -static-libstdc++)
  endif()
  if(NOT WIN32)
    find_package(Threads REQUIRED)
    target_link_libraries(trivox PRIVATE Threads::Threads)
  endif()
endif()

if(TRIVOX_TESTS AND NOT ANDROID AND NOT CMAKE_CROSSCOMPILING)
  enable_testing()
  add_executable(trivox_tests tests/tests.cpp)
  target_link_libraries(trivox_tests PRIVATE engine)
  add_test(NAME unit COMMAND trivox_tests)
endif()
