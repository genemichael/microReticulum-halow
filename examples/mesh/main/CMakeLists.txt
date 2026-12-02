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
# The page must fit in ONE Reticulum packet on the smallest link (MTU 500, about 409 bytes of page).
# A longer reply is sent as a resource transfer, which does not complete against Python Reticulum
# with microReticulum 0.5.0 (seen 2026-11-16). Keep pages short; split long content across pages.
file(SIZE "${RNS_PAGE_SRC}" RNS_PAGE_BYTES)
if(RNS_PAGE_BYTES GREATER 400)
    message(FATAL_ERROR "NomadNet page is ${RNS_PAGE_BYTES} bytes; the limit is 400. Shorten ${RNS_PAGE_SRC}.")
endif()
configure_file("${RNS_PAGE_SRC}" "${CMAKE_BINARY_DIR}/rns_page.mu" COPYONLY)

idf_component_register(
    SRCS "app_main.c" "rns_task.cpp" "TcpClientInterface.cpp" "UdpInterface.cpp" "TcpServerInterface.cpp" "softap.c"
         "nodecfg.c" "nodelog.c" "portal.c"
    INCLUDE_DIRS "."
    REQUIRES urns halow nvs_flash esp_wifi esp_netif esp_event lwip esp_http_server mbedtls esp_driver_gpio efuse
    EMBED_TXTFILES "${CMAKE_BINARY_DIR}/rns_page.mu"
)
