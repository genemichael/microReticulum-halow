// Stand-in for ESP-IDF's esp_netif.h so that examples/mesh/main/UdpInterface.cpp compiles
// unchanged on Linux (and macOS). The "ifkey" is the name of a network interface, for
// example br-lan. Only the three things UdpInterface.cpp uses are here.
#pragma once
#include <stdint.h>
#include <string.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>

#define ESP_OK 0

typedef struct { char name[IFNAMSIZ]; } esp_netif_t;
typedef struct { uint32_t addr; } esp_ip4_addr_shim_t;
typedef struct { esp_ip4_addr_shim_t ip, netmask, gw; } esp_netif_ip_info_t;

static inline esp_netif_t* esp_netif_get_handle_from_ifkey(const char* ifkey) {
	static esp_netif_t handle;
	strncpy(handle.name, ifkey, IFNAMSIZ - 1);
	handle.name[IFNAMSIZ - 1] = 0;
	return &handle;
}

// First IPv4 address of the named interface. Returns ESP_OK, or -1 when it has none.
static inline int esp_netif_get_ip_info(esp_netif_t* netif, esp_netif_ip_info_t* info) {
	memset(info, 0, sizeof(*info));
	struct ifaddrs* list = NULL;
	if (getifaddrs(&list) != 0) return -1;
	int found = -1;
	for (struct ifaddrs* a = list; a != NULL; a = a->ifa_next) {
		if (a->ifa_addr == NULL || a->ifa_netmask == NULL) continue;
		if (a->ifa_addr->sa_family != AF_INET) continue;
		if (strcmp(a->ifa_name, netif->name) != 0) continue;
		info->ip.addr = ((struct sockaddr_in*)a->ifa_addr)->sin_addr.s_addr;
		info->netmask.addr = ((struct sockaddr_in*)a->ifa_netmask)->sin_addr.s_addr;
		found = ESP_OK;
		break;
	}
	freeifaddrs(list);
	return found;
}

// lwIP has inet_ntoa_r; Linux and macOS do not.
static inline char* inet_ntoa_r(struct in_addr a, char* buf, int len) {
	inet_ntop(AF_INET, &a, buf, (socklen_t)len);
	return buf;
}
