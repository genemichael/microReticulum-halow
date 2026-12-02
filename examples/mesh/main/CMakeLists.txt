# SPDX-License-Identifier: Apache-2.0

# The NomadNet page served by the node. RNS_PAGE_FILE (environment) names the text to use;
# otherwise the default page. It is copied into the build directory under a fixed name so
# the embedded symbol name does not depend on where the file came from.
if(DEFINED ENV{RNS_PAGE_FILE} AND EXISTS "$ENV{RNS_PAGE_FILE}")
    set(RNS_PAGE_SRC "$ENV{RNS_PAGE_FILE}")
else()
    set(RNS_PAGE_SRC "${CMAKE_CURRENT_LIST_DIR}/page.default.mu")
endif()
message(STATUS "NomadNet page: ${RNS_PAGE_SRC}")
# The page limit is 400 bytes: that fits in ONE Reticulum packet on the smallest link (MTU 500).
# A longer reply is sent as a resource transfer. That did not complete on a link with MTU above 500
# (any link over TCP) until patches/microReticulum-link-packet-mtu.patch; with the patch it passes on
# a computer but has not yet been shown on a board. RNS_PAGE_MAX (environment) raises the limit for a
# test image.
if(DEFINED ENV{RNS_PAGE_MAX})
    set(RNS_PAGE_LIMIT "$ENV{RNS_PAGE_MAX}")
else()
    set(RNS_PAGE_LIMIT 400)
endif()
file(SIZE "${RNS_PAGE_SRC}" RNS_PAGE_BYTES)
if(RNS_PAGE_BYTES GREATER RNS_PAGE_LIMIT)
    message(FATAL_ERROR "NomadNet page is ${RNS_PAGE_BYTES} bytes; the limit is ${RNS_PAGE_LIMIT}. Shorten ${RNS_PAGE_SRC}.")
endif()
message(STATUS "NomadNet page: ${RNS_PAGE_BYTES} bytes, limit ${RNS_PAGE_LIMIT}")
configure_file("${RNS_PAGE_SRC}" "${CMAKE_BINARY_DIR}/rns_page.mu" COPYONLY)

idf_component_register(
    SRCS "app_main.c" "rns_task.cpp" "TcpClientInterface.cpp" "UdpInterface.cpp" "TcpServerInterface.cpp" "softap.c"
         "nodecfg.c" "nodelog.c" "portal.c" "RnodeBle.cpp"
    INCLUDE_DIRS "."
    REQUIRES urns halow nvs_flash esp_wifi esp_netif esp_event lwip esp_http_server mbedtls esp_driver_gpio efuse bt esp_timer
    EMBED_TXTFILES "${CMAKE_BINARY_DIR}/rns_page.mu"
)

# Catch the HaLow driver's "chip restart required" call so the board can restart itself.
# See __wrap_mmint_mmdrv_host_hw_restart_required in app_main.c.
target_link_options(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=mmint_mmdrv_host_hw_restart_required")
