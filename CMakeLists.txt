cmake_minimum_required(VERSION 3.5)
project(otclient)

if(CMAKE_BASE_NAME STREQUAL "em++")
    set(WASM ON)
endif()

set(CMAKE_CXX_STANDARD 17)

# default build type
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE "Release")
endif()

option(FRAMEWORK_SOUND "Use SOUND " OFF)

# SOM LIGADO NO BUILD WEB.
#
# Os alarmes do bot (vBot/alarms.lua) chamam playSound, que passa por
# g_sounds -- e g_sounds SO EXISTE se FRAMEWORK_SOUND estiver ligado. Com ele
# desligado (o padrao do upstream) getSoundChannel() devolve nil e o playSound
# retorna na primeira linha: todo alarme sai calado, sem um erro sequer no log.
# Era exatamente esse o sintoma de "os alarmes nao tocam nada".
#
# FORCE porque o cache do CMake ja tem OFF gravado de builds anteriores, e um
# option() simples nao sobrescreve valor cacheado -- ficaria desligado em
# silencio, que e o mesmo tipo de falha muda que estamos consertando.
if(WASM)
    set(FRAMEWORK_SOUND ON CACHE BOOL "Use SOUND " FORCE)
endif()
option(FRAMEWORK_GRAPHICS "Use GRAPHICS " ON)
option(FRAMEWORK_XML "Use XML " ON)
option(FRAMEWORK_NET "Use NET " ON)

# [SSP] Build "capado": remove o protocolo do jogo (wire/opcodes/login que usa
# XTEA+RSA) do binario. O client streamado (BROWSER) so renderiza estado que vem
# do relay via StateDecoder; nao contem protocolgame.cpp/parse/send. O
# ProtocolGame vira um stub vazio (protocolgame_stub.cpp) so pra o link fechar --
# nunca e instanciado no browser (enterSspMode nao cria ProtocolGame).
option(BROWSER_STATE_CLIENT "Strip game protocol (wire/opcodes/login) from the build" OFF)
if(BROWSER_STATE_CLIENT)
    add_definitions(-DBROWSER_STATE_CLIENT)
    message(STATUS "BROWSER_STATE_CLIENT=ON -- protocolo do jogo REMOVIDO do binario")
endif()

include(src/framework/CMakeLists.txt)
include(src/client/CMakeLists.txt)

# functions map for reading backtraces
if(NOT APPLE AND NOT WASM)
    set(CMAKE_CXX_LINK_FLAGS "${CMAKE_CXX_LINK_FLAGS} -no-pie -Wl,-Map=${PROJECT_NAME}.map")
endif()

set(executable_SOURCES
    src/main.cpp
)

# add executable icon for win32 platforms
if(WIN32)
    add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/otcicon.o
                       COMMAND ${CMAKE_RC_COMPILER}
                       -I${CMAKE_CURRENT_SOURCE_DIR}/src
                       -i${CMAKE_CURRENT_SOURCE_DIR}/src/otcicon.rc
                       -o ${CMAKE_CURRENT_BINARY_DIR}/otcicon.o)
    set(executable_SOURCES ${executable_SOURCES} otcicon.o)
endif()

if(VERSION)
    add_definitions(-D"VERSION=\\"${VERSION}\\"")
endif()

# add client executable
add_executable(${PROJECT_NAME} ${framework_SOURCES} ${client_SOURCES} ${executable_SOURCES})
target_link_libraries(${PROJECT_NAME} ${framework_LIBRARIES})

if(APPLE AND USE_STATIC_LIBS)
    target_link_libraries(${PROJECT_NAME} "-framework Foundation" "-framework IOKit")
endif()
