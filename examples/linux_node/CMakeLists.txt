cmake_minimum_required(VERSION 3.15)
project(rns_halow_node CXX C)
set(CMAKE_CXX_STANDARD 17)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE MinSizeRel)
endif()

# Libraries fetched by tools/fetch_deps.sh, and the board's own interface source, unchanged.
set(L ${CMAKE_CURRENT_SOURCE_DIR}/../../deps)
set(M ${CMAKE_CURRENT_SOURCE_DIR}/../mesh/main)

file(GLOB_RECURSE RNS_SRCS ${L}/microReticulum/src/*.cpp ${L}/microReticulum/src/*.c)
file(GLOB CRYPTO_SRCS ${L}/Crypto/*.cpp)

add_executable(rns-halow-node main.cpp ${M}/UdpInterface.cpp ${RNS_SRCS} ${CRYPTO_SRCS})
target_include_directories(rns-halow-node PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/shim ${M}
  ${L}/microReticulum/src ${L}/Crypto ${L}/microStore/include
  ${L}/ArduinoJson/src ${L}/MsgPack ${L}/ArxContainer ${L}/ArxTypeTraits ${L}/DebugLog)
target_compile_definitions(rns-halow-node PRIVATE
  USTORE_USE_NOOPFS MSGPACK_USE_BOOST=OFF DEBUGLOG_DEFAULT_LOG_LEVEL_ERROR)
target_compile_options(rns-halow-node PRIVATE -w -ffunction-sections -fdata-sections)
if(RNS_STATIC)
  target_link_options(rns-halow-node PRIVATE -static)
endif()
