// Reticulum UDP broadcast interface on lwIP sockets, no Arduino layer.
// Same scheme as UDPInterface.h in microReticulum_Firmware and Python RNS UDPInterface:
// one Reticulum packet per UDP datagram, no framing, sent to the subnet broadcast address.
// Every node on the same IP subnet that listens on the port hears it, so no server is needed.
//
// A radio sends a broadcast frame once and never learns whether it arrived. With unicast
// copies on (the default), each packet is also sent straight to every neighbour heard
// recently, because the radio acknowledges and retries a frame addressed to one station.
// Receivers drop the second copy. The broadcast is still sent, so a new neighbour, or a
// host that can only be reached by broadcast, still hears everything.
#pragma once
#include <microReticulum/Interface.h>
#include <microReticulum/Bytes.h>
#include <microReticulum/Log.h>
#include <string>
#include <stdint.h>

class UdpInterface : public RNS::InterfaceImpl {
public:
	// ifkey names the esp_netif whose address and netmask give the broadcast address.
	UdpInterface(const char* ifkey, uint16_t port, bool unicast_copies, const char* name = "UdpInterface");
	virtual ~UdpInterface();
	virtual bool start();
	virtual void stop();
	virtual void loop();
	bool online() const { return _sock >= 0; }
	uint32_t rx_frames() const { return _rx_frames; }
	uint32_t tx_frames() const { return _tx_frames; }
	uint32_t tx_errors() const { return _tx_errors; }
	uint32_t unicast_tx() const { return _unicast_tx; }
	uint32_t dup_rx() const { return _dup_rx; }
	unsigned neighbours() const;
	virtual inline std::string toString() const { return "UdpInterface[" + std::to_string(_port) + "]"; }
protected:
	virtual bool send_outgoing(const RNS::Bytes& data);
private:
	static const uint16_t HW_MTU = 1064;
	bool open_socket();
	std::string _ifkey;
	uint16_t _port;
	int _sock = -1;
	bool _started = false;
	uint32_t _own_addr = 0;         // network byte order
	uint32_t _broadcast_addr = 0;   // network byte order
	uint64_t _next_open_ms = 0;
	uint32_t _rx_frames = 0;
	uint32_t _tx_frames = 0;
	uint32_t _tx_errors = 0;
	uint8_t _rxbuf[HW_MTU];

	// Neighbours: source addresses heard on this subnet, forgotten after NEIGHBOUR_TTL_MS of silence.
	static const unsigned MAX_NEIGHBOURS = 8;
	struct Neighbour { uint32_t addr; uint64_t last_ms; };
	Neighbour _neighbours[MAX_NEIGHBOURS] = {};
	void heard(uint32_t addr);
	bool _unicast_copies;
	uint32_t _netmask = 0;          // network byte order
	uint32_t _unicast_tx = 0;

	// Recent datagrams, to drop the second copy when a packet arrives by broadcast and by unicast.
	static const unsigned SEEN_SLOTS = 32;
	struct Seen { uint32_t hash; uint16_t len; uint64_t at_ms; };
	Seen _seen[SEEN_SLOTS] = {};
	unsigned _seen_next = 0;
	bool seen_before(const uint8_t* buf, size_t len);
	uint32_t _dup_rx = 0;
};
