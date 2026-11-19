#include "UdpInterface.h"
#include <microReticulum/Utilities/OS.h>
#include "esp_netif.h"
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <string.h>

#define UDP_REOPEN_MS 5000

using namespace RNS;

static uint64_t now_ms() { return Utilities::OS::ltime(); }

UdpInterface::UdpInterface(const char* ifkey, uint16_t port, const char* name)
	: InterfaceImpl(name), _ifkey(ifkey), _port(port) {
	_IN = true;
	_OUT = true;
	_HW_MTU = HW_MTU;
	_FIXED_MTU = true;
	_bitrate = 1000000;
	_online = false;
}

UdpInterface::~UdpInterface() { stop(); }

bool UdpInterface::start() {
	_started = true;
	_next_open_ms = 0;
	return true;
}

void UdpInterface::stop() {
	_started = false;
	if (_sock >= 0) { close(_sock); _sock = -1; }
	_online = false;
}

bool UdpInterface::open_socket() {
	esp_netif_t* netif = esp_netif_get_handle_from_ifkey(_ifkey.c_str());
	esp_netif_ip_info_t ip;
	if (netif == NULL || esp_netif_get_ip_info(netif, &ip) != ESP_OK || ip.ip.addr == 0) {
		INFOF("UdpInterface: interface %s has no address yet", _ifkey.c_str());
		return false;
	}
	_own_addr = ip.ip.addr;
	_broadcast_addr = ip.ip.addr | ~ip.netmask.addr;

	int s = socket(AF_INET, SOCK_DGRAM, 0);
	if (s < 0) { ERRORF("UdpInterface: socket() failed, errno %d", errno); return false; }
	int one = 1;
	setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	if (setsockopt(s, SOL_SOCKET, SO_BROADCAST, &one, sizeof(one)) != 0) {
		WARNINGF("UdpInterface: SO_BROADCAST refused, errno %d", errno);
	}
	struct sockaddr_in addr;
	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_port = htons(_port);
	addr.sin_addr.s_addr = htonl(INADDR_ANY);
	if (bind(s, (struct sockaddr*)&addr, sizeof(addr)) != 0) {
		ERRORF("UdpInterface: bind to port %u failed, errno %d", _port, errno);
		close(s);
		return false;
	}
	fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) | O_NONBLOCK);
	_sock = s;
	_online = true;
	struct in_addr b; b.s_addr = _broadcast_addr;
	char bbuf[16];
	inet_ntoa_r(b, bbuf, sizeof(bbuf));
	INFOF("UdpInterface: listening on port %u, broadcasting to %s", _port, bbuf);
	return true;
}

void UdpInterface::loop() {
	if (!_started) return;
	if (_sock < 0) {
		uint64_t now = now_ms();
		if (now < _next_open_ms) return;
		if (!open_socket()) _next_open_ms = now + UDP_REOPEN_MS;
		return;
	}
	for (int rounds = 0; rounds < 16; rounds++) {
		struct sockaddr_in from;
		socklen_t fromlen = sizeof(from);
		ssize_t n = recvfrom(_sock, _rxbuf, sizeof(_rxbuf), 0, (struct sockaddr*)&from, &fromlen);
		if (n <= 0) break;
		if (from.sin_addr.s_addr == _own_addr) continue;   // our own broadcast, if the stack returns it
		_rx_frames++;
		Bytes data(_rxbuf, (size_t)n);
		try { InterfaceImpl::handle_incoming(data); }
		catch (const std::exception& e) { ERRORF("UdpInterface: handle_incoming: %s", e.what()); }
	}
}

bool UdpInterface::send_outgoing(const Bytes& data) {
	bool ok = false;
	try {
		if (_sock >= 0 && data.size() <= HW_MTU) {
			struct sockaddr_in to;
			memset(&to, 0, sizeof(to));
			to.sin_family = AF_INET;
			to.sin_port = htons(_port);
			to.sin_addr.s_addr = _broadcast_addr;
			ssize_t n = sendto(_sock, data.data(), data.size(), 0, (struct sockaddr*)&to, sizeof(to));
			ok = (n == (ssize_t)data.size());
			if (ok) _tx_frames++;
			else { _tx_errors++; DEBUGF("UdpInterface: sendto failed, errno %d", errno); }
		}
		InterfaceImpl::handle_outgoing(data);
	}
	catch (const std::exception& e) {
		ERRORF("UdpInterface: send_outgoing: %s", e.what());
		ok = false;
	}
	return ok;
}
