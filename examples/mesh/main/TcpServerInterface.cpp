#include "TcpServerInterface.h"
#include <microReticulum/Utilities/OS.h>
#include "esp_netif.h"
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <string.h>
#include <stdio.h>
#ifdef ESP_PLATFORM
#include "node.h"
#define printf node_printf   // console lines also go to the log shown on the settings page
#endif

#define HDLC_FLAG     0x7E
#define HDLC_ESC      0x7D
#define HDLC_ESC_MASK 0x20
// A client that cannot take data for this long is dropped, so one stuck phone cannot hold up
// the Reticulum task (and with it the HaLow side). 20 tries of 5 ms = 100 ms at most.
#define TCP_WRITE_STALL_TRIES 20
#define TCP_WRITE_STALL_S     0.005
#define TCP_LISTEN_RETRY_MS   2000

using namespace RNS;

static uint64_t now_ms() { return Utilities::OS::ltime(); }

// ---------------------------------------------------------------- one client

TcpServerClient::TcpServerClient(const char* name) : InterfaceImpl(name), _peer("none") {
	_IN = true;
	_OUT = true;
	_HW_MTU = HW_MTU;
	_FIXED_MTU = true;
	_bitrate = 1000000;
	_online = false;
}

TcpServerClient::~TcpServerClient() { stop(); }

bool TcpServerClient::start() { return true; }

void TcpServerClient::stop() { drop("stopped"); }

void TcpServerClient::attach(int sock, const char* peer) {
	drop("replaced");
	_peer = peer;
	_sock = sock;
	_online = true;
	printf("RNS: TCP client connected from %s on %s\n", peer, _name.c_str());
}

void TcpServerClient::drop(const char* why) {
	if (_sock >= 0) {
		close(_sock);
		_sock = -1;
		printf("RNS: TCP client %s gone (%s)\n", _peer.c_str(), why);
	}
	_online = false;
	_in_frame = false;
	_escape = false;
	_truncated = false;
	_rxlen = 0;
}

void TcpServerClient::loop() {
	if (_sock < 0) return;
	uint8_t buf[256];
	for (int rounds = 0; rounds < 16 && _sock >= 0; rounds++) {
		ssize_t n = recv(_sock, buf, sizeof(buf), 0);
		if (n > 0) {
			for (ssize_t i = 0; i < n; i++) deframe(buf[i]);
		} else if (n == 0) {
			drop("client closed");
		} else {
			if (errno != EAGAIN && errno != EWOULDBLOCK) drop("recv error");
			break;
		}
	}
}

void TcpServerClient::deframe(uint8_t byte) {
	if (byte == HDLC_FLAG) {
		if (_in_frame && _rxlen > 0) {
			if (_truncated) {
				WARNINGF("TcpServerClient: dropped oversized frame (>%d bytes)", HW_MTU);
			} else {
				Bytes data(_rxbuf, _rxlen);
				_rx_frames++;
				try { InterfaceImpl::handle_incoming(data); }
				catch (const std::exception& e) { ERRORF("TcpServerClient: handle_incoming: %s", e.what()); }
			}
		}
		_in_frame = true;
		_escape = false;
		_truncated = false;
		_rxlen = 0;
	} else if (_in_frame) {
		if (_escape) {
			byte ^= HDLC_ESC_MASK;
			_escape = false;
		} else if (byte == HDLC_ESC) {
			_escape = true;
			return;
		}
		if (_rxlen < HW_MTU) _rxbuf[_rxlen++] = byte; else _truncated = true;
	}
}

bool TcpServerClient::write_all(const uint8_t* buf, size_t len) {
	size_t off = 0;
	int stalls = 0;
	while (off < len) {
		ssize_t n = send(_sock, buf + off, len - off, 0);
		if (n > 0) { off += (size_t)n; stalls = 0; continue; }
		if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK) && stalls++ < TCP_WRITE_STALL_TRIES) {
			Utilities::OS::sleep(TCP_WRITE_STALL_S);
			continue;
		}
		return false;
	}
	return true;
}

bool TcpServerClient::send_outgoing(const Bytes& data) {
	if (_sock < 0) return false;   // empty slot: nothing to send to
	bool ok = false;
	try {
		if (data.size() <= HW_MTU) {
			size_t flen = 0;
			_frame_buf[flen++] = HDLC_FLAG;
			for (size_t i = 0; i < data.size(); i++) {
				uint8_t b = data.data()[i];
				if (b == HDLC_FLAG || b == HDLC_ESC) {
					_frame_buf[flen++] = HDLC_ESC;
					_frame_buf[flen++] = b ^ HDLC_ESC_MASK;
				} else {
					_frame_buf[flen++] = b;
				}
			}
			_frame_buf[flen++] = HDLC_FLAG;
			ok = write_all(_frame_buf, flen);
			if (ok) _tx_frames++;
			else drop("write failed or stalled");
		}
		InterfaceImpl::handle_outgoing(data);
	}
	catch (const std::exception& e) {
		ERRORF("TcpServerClient: send_outgoing: %s", e.what());
		ok = false;
	}
	return ok;
}

// ---------------------------------------------------------------- the listener

TcpServer::TcpServer(const char* ifkey, uint16_t port) : _ifkey(ifkey), _port(port) {
	for (int i = 0; i < MAX_SLOTS; i++) _slots[i] = nullptr;
}

void TcpServer::add_slot(TcpServerClient* slot) {
	if (_nslots < MAX_SLOTS) _slots[_nslots++] = slot;
}

int TcpServer::clients() const {
	int n = 0;
	for (int i = 0; i < _nslots; i++) if (_slots[i]->connected()) n++;
	return n;
}

uint32_t TcpServer::tx_frames() const {
	uint32_t n = 0;
	for (int i = 0; i < _nslots; i++) n += _slots[i]->tx_frames();
	return n;
}

uint32_t TcpServer::rx_frames() const {
	uint32_t n = 0;
	for (int i = 0; i < _nslots; i++) n += _slots[i]->rx_frames();
	return n;
}

bool TcpServer::try_listen() {
	esp_netif_t* netif = esp_netif_get_handle_from_ifkey(_ifkey.c_str());
	if (netif == NULL || !esp_netif_is_netif_up(netif)) return false;
	esp_netif_ip_info_t ip;
	if (esp_netif_get_ip_info(netif, &ip) != ESP_OK || ip.ip.addr == 0) return false;

	int s = socket(AF_INET, SOCK_STREAM, 0);
	if (s < 0) { printf("RNS: TCP server socket() failed, errno %d\n", errno); return false; }
	int one = 1;
	setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	struct sockaddr_in addr;
	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_port = htons(_port);
	addr.sin_addr.s_addr = ip.ip.addr;   // this interface only
	if (bind(s, (struct sockaddr*)&addr, sizeof(addr)) != 0) {
		printf("RNS: TCP server bind failed, errno %d\n", errno);
		close(s);
		return false;
	}
	if (listen(s, 2) != 0) {
		printf("RNS: TCP server listen failed, errno %d\n", errno);
		close(s);
		return false;
	}
	fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) | O_NONBLOCK);
	_lsock = s;
	char ipbuf[16];
	esp_ip4addr_ntoa(&ip.ip, ipbuf, sizeof(ipbuf));
	printf("RNS: TCP server listening on %s:%u (%d client slots)\n", ipbuf, (unsigned)_port, _nslots);
	return true;
}

void TcpServer::poll() {
	if (_lsock < 0) {
		uint64_t now = now_ms();
		if (now < _next_listen_ms) return;
		if (!try_listen()) { _next_listen_ms = now + TCP_LISTEN_RETRY_MS; return; }
	}
	struct sockaddr_in peer;
	socklen_t plen = sizeof(peer);
	int c = accept(_lsock, (struct sockaddr*)&peer, &plen);
	if (c < 0) {
		if (errno != EAGAIN && errno != EWOULDBLOCK) {
			// The interface went away (access point restarted). Listen again later.
			printf("RNS: TCP server accept failed, errno %d; reopening\n", errno);
			close(_lsock);
			_lsock = -1;
			_next_listen_ms = now_ms() + TCP_LISTEN_RETRY_MS;
		}
		return;
	}
	char pbuf[32];
	char ipbuf[16];
	inet_ntop(AF_INET, &peer.sin_addr, ipbuf, sizeof(ipbuf));
	snprintf(pbuf, sizeof(pbuf), "%s:%u", ipbuf, (unsigned)ntohs(peer.sin_port));

	TcpServerClient* slot = nullptr;
	for (int i = 0; i < _nslots; i++) if (!_slots[i]->connected()) { slot = _slots[i]; break; }
	if (slot == nullptr) {
		printf("RNS: TCP client %s refused, all %d slots in use\n", pbuf, _nslots);
		close(c);
		return;
	}
	int one = 1;
	setsockopt(c, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
	// Notice a phone that walked away: probe after 20 s idle, give up after 3 missed probes.
	int idle = 20, intvl = 5, cnt = 3;
	setsockopt(c, SOL_SOCKET, SO_KEEPALIVE, &one, sizeof(one));
	setsockopt(c, IPPROTO_TCP, TCP_KEEPIDLE, &idle, sizeof(idle));
	setsockopt(c, IPPROTO_TCP, TCP_KEEPINTVL, &intvl, sizeof(intvl));
	setsockopt(c, IPPROTO_TCP, TCP_KEEPCNT, &cnt, sizeof(cnt));
	fcntl(c, F_SETFL, fcntl(c, F_GETFL, 0) | O_NONBLOCK);
	slot->attach(c, pbuf);
	_new_client = true;
}
