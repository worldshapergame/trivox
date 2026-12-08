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

# ---------------------------------------------------------------- Mbed TLS (encrypted connections to the relays)
# The stock configuration plus thread safety (every relay has its own thread); src/net/config/trivox_mbedtls_config.h.
file(GLOB MBEDTLS_SRC third_party/mbedtls/library/*.c)
add_library(mbedtls_all STATIC ${MBEDTLS_SRC})
target_include_directories(mbedtls_all PUBLIC third_party/mbedtls/include src/net/config PRIVATE third_party/mbedtls/library)
target_compile_definitions(mbedtls_all PUBLIC "MBEDTLS_USER_CONFIG_FILE=\"trivox_mbedtls_config.h\"")
if(MINGW)
  target_link_libraries(mbedtls_all PUBLIC pthread bcrypt)
elseif(UNIX AND NOT ANDROID)
  find_package(Threads REQUIRED)
  target_link_libraries(mbedtls_all PUBLIC Threads::Threads)
endif()

# ---------------------------------------------------------------- libsecp256k1 (Schnorr signatures for Nostr)
add_library(secp256k1 STATIC third_party/secp256k1/src/secp256k1.c
  third_party/secp256k1/src/precomputed_ecmult.c third_party/secp256k1/src/precomputed_ecmult_gen.c)
target_include_directories(secp256k1 PUBLIC third_party/secp256k1/include)
# signing only needs the small tables: 22 KB for signing, 8 KB for checking (the defaults take over 1 MB)
target_compile_definitions(secp256k1 PRIVATE ENABLE_MODULE_EXTRAKEYS=1 ENABLE_MODULE_SCHNORRSIG=1
  ECMULT_WINDOW_SIZE=8 COMB_BLOCKS=11 COMB_TEETH=6 SECP256K1_NO_API_VISIBILITY_ATTRIBUTES)
target_compile_definitions(secp256k1 PUBLIC SECP256K1_STATIC)

# ---------------------------------------------------------------- miniupnpc, libnatpmp (asking home routers to forward a port)
set(MINIUPNPC_SRC igd_desc_parse miniupnpc minixml minisoap minissdpc miniwget upnpcommands upnpdev upnpreplyparse
  upnperrors connecthostport portlistingparse receivedata addr_is_reserved)
list(TRANSFORM MINIUPNPC_SRC PREPEND third_party/miniupnpc/src/)
list(TRANSFORM MINIUPNPC_SRC APPEND .c)
add_library(miniupnpc STATIC ${MINIUPNPC_SRC})
target_include_directories(miniupnpc PUBLIC third_party/miniupnpc/include PRIVATE third_party/miniupnpc/src)
target_compile_definitions(miniupnpc PUBLIC MINIUPNP_STATICLIB)
set(NATPMP_SRC third_party/libnatpmp/natpmp.c third_party/libnatpmp/getgateway.c)
if(WIN32)
  list(APPEND NATPMP_SRC third_party/libnatpmp/wingettimeofday.c)
endif()
add_library(natpmp STATIC ${NATPMP_SRC})
target_include_directories(natpmp PUBLIC third_party/libnatpmp)
target_compile_definitions(natpmp PUBLIC NATPMP_STATICLIB PRIVATE ENABLE_STRNATPMPERR)
if(WIN32)
  target_compile_definitions(miniupnpc PRIVATE _WIN32_WINNT=0x0601)
  target_link_libraries(miniupnpc PUBLIC ws2_32 iphlpapi)
  target_link_libraries(natpmp PUBLIC ws2_32 iphlpapi)
else()
  target_compile_definitions(miniupnpc PRIVATE MINIUPNPC_SET_SOCKET_TIMEOUT MINIUPNPC_GET_SRC_ADDR _BSD_SOURCE
    _DEFAULT_SOURCE _XOPEN_SOURCE=600)
endif()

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
target_link_libraries(engine PUBLIC SDL3::SDL3-static lua54 miniz kcp juice-static mbedtls_all secp256k1 miniupnpc natpmp)
target_compile_definitions(engine PUBLIC JUICE_STATIC)
# where a player's report about another player goes (Play together > Players > Report): an email address. Without
# one, a report is copied for the player to send themselves. The store builds set it.
set(TRIVOX_SUPPORT_EMAIL "" CACHE STRING "The address players' reports are sent to")
target_compile_definitions(engine PRIVATE "TRIVOX_SUPPORT_EMAIL=\"${TRIVOX_SUPPORT_EMAIL}\"")
# automatic updates from GitHub releases (src/update/updater.h): CI gives each build its number (the Build
# workflow's run number) and the repository whose releases it updates from. A build without them, such as one made
# by hand, never updates itself; the Play Store build turns updating off, because Google Play updates it.
set(TRIVOX_BUILD 0 CACHE STRING "This build's number: copies update to releases with a higher one (0: never)")
set(TRIVOX_UPDATE_REPO "" CACHE STRING "The GitHub repository (owner/name) whose releases copies update from")
option(TRIVOX_SELF_UPDATE "Copies update themselves from GitHub releases (off for the Play Store build)" ON)
if(NOT TRIVOX_BUILD MATCHES "^[0-9]+$")
  message(FATAL_ERROR "TRIVOX_BUILD must be a whole number, not '${TRIVOX_BUILD}'")
endif()
if(NOT TRIVOX_UPDATE_REPO MATCHES "^([A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+)?$")
  message(FATAL_ERROR "TRIVOX_UPDATE_REPO must be owner/name, not '${TRIVOX_UPDATE_REPO}'")
endif()
if(TRIVOX_SELF_UPDATE)
  set(TRIVOX_SELF_UPDATE_DEF 1)
else()
  set(TRIVOX_SELF_UPDATE_DEF 0)
endif()
# (only the updater's file sees them, so a new build number recompiles that file alone)
set_source_files_properties(src/update/updater.cpp PROPERTIES COMPILE_DEFINITIONS
  "TRIVOX_BUILD=${TRIVOX_BUILD};TRIVOX_UPDATE_REPO=\"${TRIVOX_UPDATE_REPO}\";TRIVOX_SELF_UPDATE=${TRIVOX_SELF_UPDATE_DEF}")
if(MSVC)
  target_compile_options(engine PRIVATE /fp:precise /W3)
else()
  # determinism: no fused multiply-add contraction, no fast-math
  target_compile_options(engine PUBLIC -ffp-contract=off -fno-fast-math)
  target_compile_options(engine PRIVATE -Wall -Wno-unused-function -Wno-missing-braces)
endif()
if(WIN32)
  target_link_libraries(engine PUBLIC ws2_32 bcrypt crypt32)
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
