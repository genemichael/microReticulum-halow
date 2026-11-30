// The RC32-68 transport node as a Linux program, for HaLow routers that run OpenWrt
// (Heltec HD01, HT-H7608). Same library, same UdpInterface.cpp as the board image:
// one Reticulum packet per UDP datagram, broadcast to the subnet plus a unicast copy
// to each neighbour heard. It is meant for a mesh with the radio's own forwarding off,
// where Reticulum carries every hop.
//
// Usage: rns-halow-node -i <interface> [-p port] [-n name] [-k keyfile] [-g pagefile]
//                       [-a announce_seconds] [-t 0|1] [-u 0|1] [-m paths] [-v loglevel]
#include "UdpInterface.h"
#include <microStore/FileSystem.h>
#include <microStore/Adapters/NoopFileSystem.h>
#include <microReticulum.h>
#include <RNG.h>
#include <MsgPack.h>
#include <string>
#include <unistd.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <fcntl.h>

static RNS::Reticulum reticulum({RNS::Type::NONE});
static RNS::Interface udp_interface(RNS::Type::NONE);
static RNS::Identity identity({RNS::Type::NONE});
static RNS::Destination destination({RNS::Type::NONE});
static std::string page = ">HaLow node\n\nA Reticulum transport node on a HaLow router.\n";

// A page must fit one packet on the smallest link (see the findings doc, 2026-11-16).
static const size_t PAGE_MAX = 400;
static const size_t KEY_LEN = 64;

static RNS::Bytes serve_index(const RNS::Bytes& path, const RNS::Bytes& data, const RNS::Bytes& request_id,
		const RNS::Bytes& link_id, const RNS::Identity& remote_identity, double requested_at) {
	printf("RNS: page %s requested on link %s\n", path.toString().c_str(), link_id.toHex().c_str());
	MsgPack::Packer packer;
	packer.packBinary(reinterpret_cast<const uint8_t*>(page.data()), page.size());
	return RNS::Bytes(packer.data(), packer.size());
}

static void link_established(RNS::Link& link) {
	printf("RNS: link established %s\n", link.hash().toHex().c_str());
}

static bool urandom(uint8_t* buf, size_t len) {
	int fd = open("/dev/urandom", O_RDONLY);
	if (fd < 0) return false;
	ssize_t n = read(fd, buf, len);
	close(fd);
	return n == (ssize_t)len;
}

// The identity's private key, kept in a file so the node's address survives a restart.
static bool load_key(const char* path, RNS::Identity& id) {
	FILE* f = fopen(path, "rb");
	if (f == NULL) return false;
	uint8_t key[KEY_LEN];
	size_t n = fread(key, 1, sizeof(key), f);
	fclose(f);
	return n == KEY_LEN && id.load_private_key(RNS::Bytes(key, KEY_LEN));
}

static bool save_key(const char* path, const RNS::Identity& id) {
	RNS::Bytes key = id.get_private_key();
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
	if (fd < 0) return false;
	ssize_t n = write(fd, key.data(), key.size());
	close(fd);
	return n == (ssize_t)key.size();
}

static int usage() {
	fprintf(stderr,
		"usage: rns-halow-node -i <interface> [options]\n"
		"  -i name   network interface that carries the HaLow subnet, for example br-lan\n"
		"  -p port   UDP port (4242)\n"
		"  -n name   node name carried in the announce (\"HaLow node\")\n"
		"  -k file   identity key file; made on first run. Without it the address changes at each start\n"
		"  -g file   NomadNet page text, at most 400 bytes\n"
		"  -a secs   announce interval (300)\n"
		"  -t 0|1    transport, forward for others (1)\n"
		"  -u 0|1    unicast copies to neighbours (1)\n"
		"  -m count  most paths and identities to remember (500)\n"
		"  -v level  log level 0 to 7 (4)\n");
	return 2;
}

int main(int argc, char** argv) {
	const char* ifname = NULL; const char* keyfile = NULL; const char* pagefile = NULL;
	std::string name = "HaLow node";
	int port = 4242, announce_s = 300, transport = 1, unicast = 1, paths = 500, level = 4;
	int c;
	while ((c = getopt(argc, argv, "i:p:n:k:g:a:t:u:m:v:")) != -1) {
		switch (c) {
			case 'i': ifname = optarg; break;
			case 'p': port = atoi(optarg); break;
			case 'n': name = optarg; break;
			case 'k': keyfile = optarg; break;
			case 'g': pagefile = optarg; break;
			case 'a': announce_s = atoi(optarg); break;
			case 't': transport = atoi(optarg); break;
			case 'u': unicast = atoi(optarg); break;
			case 'm': paths = atoi(optarg); break;
			case 'v': level = atoi(optarg); break;
			default: return usage();
		}
	}
	if (ifname == NULL || port <= 0 || port > 65535 || announce_s < 30 || paths < 10) return usage();
	setvbuf(stdout, NULL, _IOLBF, 0);

	if (pagefile != NULL) {
		FILE* f = fopen(pagefile, "rb");
		if (f == NULL) { fprintf(stderr, "cannot read page file %s\n", pagefile); return 1; }
		char buf[PAGE_MAX + 2];
		size_t n = fread(buf, 1, sizeof(buf), f);
		fclose(f);
		if (n > PAGE_MAX) { fprintf(stderr, "page file is over %zu bytes\n", PAGE_MAX); return 1; }
		page.assign(buf, n);
	}

	UdpInterface* udp = nullptr;
	try {
		RNS::loglevel((RNS::LogLevel)level);
		// The library refuses to start with no filesystem registered. Nothing is stored
		// through it; the identity key is kept by this program (-k).
		microStore::FileSystem filesystem{microStore::Adapters::NoopFileSystem()};
		RNS::Utilities::OS::register_filesystem(filesystem);

		udp = new UdpInterface(ifname, (uint16_t)port, unicast != 0, "UdpBroadcast");
		udp_interface = udp;
		udp_interface.mode(RNS::Type::Interface::MODE_GATEWAY);
		RNS::Transport::register_interface(udp_interface);

		reticulum = RNS::Reticulum();   // calls RNG.begin()
		RNS::Transport::path_table_maxsize(paths);
		RNS::Identity::known_destinations_maxsize(paths);
		RNS::Transport::hashlist_maxsize(paths * 2);

		// The Crypto library has no random source of its own off the microcontrollers.
		// Seed it from the kernel before any key is made, and refuse to run without it.
		uint8_t seed[64];
		if (!urandom(seed, sizeof(seed))) { fprintf(stderr, "cannot read /dev/urandom\n"); return 1; }
		RNG.stir(seed, sizeof(seed), sizeof(seed) * 8);

		reticulum.transport_enabled(transport != 0);
		reticulum.start();
		udp_interface.start();
		printf("RNS: interface %s port %d, transport %s\n", ifname, port, transport ? "ENABLED" : "disabled");

		identity = RNS::Identity();
		if (keyfile != NULL) {
			if (load_key(keyfile, identity)) printf("RNS: identity loaded from %s\n", keyfile);
			else if (save_key(keyfile, identity)) printf("RNS: new identity saved to %s\n", keyfile);
			else { fprintf(stderr, "cannot write key file %s\n", keyfile); return 1; }
		}
		destination = RNS::Destination(identity, RNS::Type::Destination::IN, RNS::Type::Destination::SINGLE, "nomadnetwork", "node");
		destination.set_link_established_callback(link_established);
		destination.register_request_handler(RNS::Bytes("/page/index.mu"), serve_index, RNS::Type::Destination::ALLOW_ALL);
		printf("RNS: NomadNet node \"%s\" destination hash %s\n", name.c_str(), destination.hash().toHex().c_str());
	}
	catch (const std::exception& e) {
		fprintf(stderr, "RNS: setup failed: %s\n", e.what());
		return 1;
	}

	bool was_online = false;
	uint64_t last_announce_ms = 0, last_status_ms = 0;
	while (true) {
		try {
			reticulum.loop();
			uint32_t r;
			if (urandom((uint8_t*)&r, sizeof(r))) RNG.stir((const uint8_t*)&r, sizeof(r), 0);

			uint64_t now = RNS::Utilities::OS::ltime();
			bool online = udp->online();
			if (online && (!was_online || now - last_announce_ms >= (uint64_t)announce_s * 1000ULL)) {
				destination.announce(RNS::Bytes(name.c_str()));
				last_announce_ms = now;
				printf("RNS: announce sent, destination %s\n", destination.hash().toHex().c_str());
			}
			was_online = online;

			if (now - last_status_ms >= 60000ULL) {
				last_status_ms = now;
				printf("RNS: status udp_online=%d udp_tx=%u udp_rx=%u udp_tx_err=%u udp_uni_tx=%u udp_dup_rx=%u udp_nbrs=%u\n",
					(int)online, (unsigned)udp->tx_frames(), (unsigned)udp->rx_frames(), (unsigned)udp->tx_errors(),
					(unsigned)udp->unicast_tx(), (unsigned)udp->dup_rx(), (unsigned)udp->neighbours());
			}
		}
		catch (const std::exception& e) {
			printf("RNS: loop exception: %s\n", e.what());
		}
		usleep(10000);
	}
	return 0;
}
