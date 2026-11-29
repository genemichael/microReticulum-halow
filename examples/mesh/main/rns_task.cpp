// microReticulum transport node beside the HaLow mesh example. Interfaces, each optional:
// a Reticulum TCP client to a server reachable over the mesh, and a UDP broadcast interface
// that reaches every node on the mesh subnet with no server. No filesystem: the node has a new identity at each restart.
#include "TcpClientInterface.h"
#include "UdpInterface.h"
#include "TcpServerInterface.h"
#include <microStore/FileSystem.h>
#include <microStore/Adapters/NoopFileSystem.h>
#include <microReticulum.h>
#include <RNG.h>
#include <MsgPack.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_heap_caps.h"
#include <time.h>
#include <stdio.h>

#include "sdkconfig.h"
#define RNS_PI_HOST          CONFIG_RNS_TCP_HOST
#define RNS_PI_PORT          CONFIG_RNS_TCP_PORT
#define RNS_ANNOUNCE_EVERY_S CONFIG_RNS_ANNOUNCE_INTERVAL_S
#define RNS_STATUS_EVERY_S   10

static RNS::Reticulum reticulum({RNS::Type::NONE});
static RNS::Interface tcp_interface(RNS::Type::NONE);
static RNS::Interface tcp_interface2(RNS::Type::NONE);
static RNS::Interface udp_interface(RNS::Type::NONE);
#ifdef CONFIG_RNS_AP
static RNS::Interface server_interfaces[TcpServer::MAX_SLOTS] = {
	RNS::Interface(RNS::Type::NONE), RNS::Interface(RNS::Type::NONE),
	RNS::Interface(RNS::Type::NONE), RNS::Interface(RNS::Type::NONE) };
static const char* const server_slot_names[TcpServer::MAX_SLOTS] = { "TcpServerClient1", "TcpServerClient2", "TcpServerClient3", "TcpServerClient4" };
#endif
static RNS::Identity identity({RNS::Type::NONE});
static RNS::Destination destination({RNS::Type::NONE});

// One page, served at /page/index.mu, as in microReticulum examples/nomadnet.
// The text is a file built into the image: page.default.mu, or the file named by the
// RNS_PAGE_FILE environment variable at build time (build.sh uses boards/<board>/page.local.mu
// when it exists, which is git-ignored so network details stay out of git).
extern const char rns_page_start[] asm("_binary_rns_page_mu_start");
static const char* INDEX_PAGE = rns_page_start;

// The return value must already be msgpack-encoded (see the library example).
static RNS::Bytes serve_index(const RNS::Bytes& path, const RNS::Bytes& data, const RNS::Bytes& request_id,
		const RNS::Bytes& link_id, const RNS::Identity& remote_identity, double requested_at) {
	printf("RNS: page %s requested on link %s\n", path.toString().c_str(), link_id.toHex().c_str());
	MsgPack::Packer packer;
	packer.packBinary(reinterpret_cast<const uint8_t*>(INDEX_PAGE), strlen(INDEX_PAGE));
	return RNS::Bytes(packer.data(), packer.size());
}

static void link_established(RNS::Link& link) {
	printf("RNS: link established %s\n", link.hash().toHex().c_str());
}

static bool mesh_has_address() {
	esp_netif_t* netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
	if (netif == NULL || !esp_netif_is_netif_up(netif)) return false;
	esp_netif_ip_info_t ip;
	if (esp_netif_get_ip_info(netif, &ip) != ESP_OK) return false;
	return ip.ip.addr != 0;
}

static void rns_task(void*) {
	printf("RNS: waiting for the mesh interface to be up with an address\n");
	while (!mesh_has_address()) vTaskDelay(pdMS_TO_TICKS(500));
	printf("RNS: mesh interface up, starting Reticulum\n");

	TcpClientInterface* tcp = nullptr;
	TcpClientInterface* tcp2 = nullptr;   // optional second server, see CONFIG_RNS_TCP_HOST2
	UdpInterface* udp = nullptr;          // optional broadcast interface, see CONFIG_RNS_UDP
	TcpServer* server = nullptr;          // optional TCP server on the 2.4 GHz access point, see CONFIG_RNS_AP
	try {
		RNS::loglevel((RNS::LogLevel)CONFIG_RNS_LOG_LEVEL);

		// The library refuses to start with no filesystem registered. Register its own
		// do-nothing adapter: nothing is stored.
		microStore::FileSystem filesystem{microStore::Adapters::NoopFileSystem()};
		RNS::Utilities::OS::register_filesystem(filesystem);

		// An empty CONFIG_RNS_TCP_HOST means no TCP link at all.
		if (strlen(RNS_PI_HOST) > 0) {
			tcp = new TcpClientInterface(RNS_PI_HOST, RNS_PI_PORT, "TcpClient1");
			tcp_interface = tcp;
			tcp_interface.mode(RNS::Type::Interface::MODE_GATEWAY);
			RNS::Transport::register_interface(tcp_interface);
		}
#ifdef CONFIG_RNS_UDP
#ifdef CONFIG_RNS_UDP_UNICAST
		const bool udp_unicast = true;
#else
		const bool udp_unicast = false;
#endif
		udp = new UdpInterface("WIFI_STA_DEF", CONFIG_RNS_UDP_PORT, udp_unicast, "UdpBroadcast");
		udp_interface = udp;
		udp_interface.mode(RNS::Type::Interface::MODE_GATEWAY);
		RNS::Transport::register_interface(udp_interface);
#endif
		if (tcp == nullptr && udp == nullptr) {
			printf("RNS: setup failed: no interface configured (set a TCP host or turn UDP on)\n");
			vTaskDelete(NULL);
			return;
		}
		if (strlen(CONFIG_RNS_TCP_HOST2) > 0) {
			tcp2 = new TcpClientInterface(CONFIG_RNS_TCP_HOST2, CONFIG_RNS_TCP_PORT2, "TcpClient2");
			tcp_interface2 = tcp2;
			tcp_interface2.mode(RNS::Type::Interface::MODE_GATEWAY);
			RNS::Transport::register_interface(tcp_interface2);
		}

#ifdef CONFIG_RNS_AP
		// One Reticulum interface per client slot, as Python's TCP server spawns one per client.
		// Gateway mode: the node looks up paths it does not know on behalf of the phones.
		server = new TcpServer("WIFI_AP_DEF", CONFIG_RNS_TCP_SERVER_PORT);
		for (int i = 0; i < CONFIG_RNS_TCP_SERVER_CLIENTS && i < TcpServer::MAX_SLOTS; i++) {
			TcpServerClient* slot = new TcpServerClient(server_slot_names[i]);
			server->add_slot(slot);
			server_interfaces[i] = slot;
			server_interfaces[i].mode(RNS::Type::Interface::MODE_GATEWAY);
			RNS::Transport::register_interface(server_interfaces[i]);
		}
#endif

		reticulum = RNS::Reticulum();   // calls RNG.begin()

		// The library only limits these tables when the app sets the limits. Left unset, the
		// path table has no limit and memory grows with every new destination heard.
		RNS::Transport::path_table_maxsize(CONFIG_RNS_PATH_TABLE_MAX);
		RNS::Identity::known_destinations_maxsize(CONFIG_RNS_PATH_TABLE_MAX);
		RNS::Transport::hashlist_maxsize(CONFIG_RNS_HASHLIST_MAX);

		// Without the Arduino layer the Crypto library finds no hardware random source
		// (RNG.cpp selects it only when ESP32 is defined). Feed the chip's hardware
		// generator in here, after RNG.begin() and before any key is made.
		uint8_t seed[64];
		esp_fill_random(seed, sizeof(seed));
		RNG.stir(seed, sizeof(seed), sizeof(seed) * 8);

#ifdef CONFIG_RNS_TRANSPORT
		reticulum.transport_enabled(true);
#else
		reticulum.transport_enabled(false);
#endif
		reticulum.start();
		if (tcp) tcp_interface.start();
		if (tcp2) tcp_interface2.start();
		if (udp) udp_interface.start();
#ifdef CONFIG_RNS_AP
		for (int i = 0; i < CONFIG_RNS_TCP_SERVER_CLIENTS && i < TcpServer::MAX_SLOTS; i++) server_interfaces[i].start();
		printf("RNS: TCP server for phones on the 2.4 GHz access point, port %d\n", CONFIG_RNS_TCP_SERVER_PORT);
#endif
		printf("RNS: interfaces tcp=%s udp=%s\n", tcp ? RNS_PI_HOST : "off", udp ? "on" : "off");
#ifdef CONFIG_RNS_TRANSPORT
		printf("RNS: transport ENABLED\n");
#else
		printf("RNS: transport disabled (endpoint)\n");
#endif

		identity = RNS::Identity();
		destination = RNS::Destination(identity, RNS::Type::Destination::IN, RNS::Type::Destination::SINGLE, "nomadnetwork", "node");
		destination.set_link_established_callback(link_established);
		destination.register_request_handler(RNS::Bytes("/page/index.mu"), serve_index, RNS::Type::Destination::ALLOW_ALL);
		printf("RNS: NomadNet node \"%s\" destination hash %s\n", CONFIG_RNS_NODE_NAME, destination.hash().toHex().c_str());
	}
	catch (const std::exception& e) {
		printf("RNS: setup failed: %s\n", e.what());
		vTaskDelete(NULL);
		return;
	}

	bool was_connected = false;
	uint64_t last_announce_ms = 0;
	uint64_t last_status_ms = 0;
	while (true) {
		try {
			reticulum.loop();
			if (server) server->poll();

			// Keep stirring hardware randomness in while running.
			uint32_t r = esp_random();
			RNG.stir((const uint8_t*)&r, sizeof(r), 0);

			uint64_t now = RNS::Utilities::OS::ltime();
			bool tcp_up = tcp && tcp->connected();
			// Something to announce on: the TCP link, or the UDP socket once it is open.
			bool connected = tcp_up || (udp && udp->online());
			bool due = connected && (!was_connected || now - last_announce_ms >= RNS_ANNOUNCE_EVERY_S * 1000ULL);
			// A phone that has just connected hears this node at once instead of waiting for the next interval.
			if (server && server->take_new_client()) due = true;
			if (due) {
				destination.announce(RNS::Bytes(CONFIG_RNS_NODE_NAME));
				last_announce_ms = now;
				printf("RNS: announce sent, destination %s\n", destination.hash().toHex().c_str());
			}
			was_connected = connected;

			if (now - last_status_ms >= RNS_STATUS_EVERY_S * 1000ULL) {
				last_status_ms = now;
				printf("RNS: status tcp_connected=%d tx_frames=%u rx_frames=%u tcp2_connected=%d tx2_frames=%u rx2_frames=%u udp_online=%d udp_tx=%u udp_rx=%u udp_tx_err=%u udp_uni_tx=%u udp_dup_rx=%u udp_nbrs=%u srv_listening=%d srv_clients=%d srv_tx=%u srv_rx=%u heap_free=%u heap_min=%u\n",
					(int)tcp_up, (unsigned)(tcp ? tcp->tx_frames() : 0), (unsigned)(tcp ? tcp->rx_frames() : 0),
					(int)(tcp2 ? tcp2->connected() : 0), (unsigned)(tcp2 ? tcp2->tx_frames() : 0), (unsigned)(tcp2 ? tcp2->rx_frames() : 0),
					(int)(udp ? udp->online() : 0), (unsigned)(udp ? udp->tx_frames() : 0), (unsigned)(udp ? udp->rx_frames() : 0), (unsigned)(udp ? udp->tx_errors() : 0),
					(unsigned)(udp ? udp->unicast_tx() : 0), (unsigned)(udp ? udp->dup_rx() : 0), (unsigned)(udp ? udp->neighbours() : 0),
					(int)(server ? server->listening() : 0), (int)(server ? server->clients() : 0), (unsigned)(server ? server->tx_frames() : 0), (unsigned)(server ? server->rx_frames() : 0),
					(unsigned)heap_caps_get_free_size(MALLOC_CAP_DEFAULT),
					(unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_DEFAULT));
			}
		}
		catch (const std::exception& e) {
			printf("RNS: loop exception: %s\n", e.what());
		}
		vTaskDelay(pdMS_TO_TICKS(10));
	}
}

extern "C" void rns_task_start(void) {
	xTaskCreate(rns_task, "rns", 24576, NULL, 4, NULL);
}

// ESP-IDF 5.4.2 has no nanosleep(); the library's non-Arduino OS::sleep() calls it.
extern "C" int nanosleep(const struct timespec* req, struct timespec* rem) {
	(void)rem;
	uint32_t ms = (uint32_t)(req->tv_sec * 1000 + req->tv_nsec / 1000000);
	vTaskDelay(pdMS_TO_TICKS(ms ? ms : 1));
	return 0;
}
