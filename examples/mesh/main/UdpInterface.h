// Reticulum UDP broadcast interface on lwIP sockets, no Arduino layer.
// Same scheme as UDPInterface.h in microReticulum_Firmware and Python RNS UDPInterface:
// one Reticulum packet per UDP datagram, no framing, sent to the subnet broadcast address.
// Every node on the same IP subnet that listens on the port hears it, so no server is needed.
#pragma once
#include <microReticulum/Interface.h>
#include <microReticulum/Bytes.h>
#include <microReticulum/Log.h>
#include <string>
#include <stdint.h>

class UdpInterface : public RNS::InterfaceImpl {
public:
	// ifkey names the esp_netif whose address and netmask give the broadcast address.
	UdpInterface(const char* ifkey, uint16_t port, const char* name = "UdpInterface");
	virtual ~UdpInterface();
	virtual bool start();
	virtual void stop();
	virtual void loop();
	bool online() const { return _sock >= 0; }
	uint32_t rx_frames() const { return _rx_frames; }
	uint32_t tx_frames() const { return _tx_frames; }
	uint32_t tx_errors() const { return _tx_errors; }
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
};
