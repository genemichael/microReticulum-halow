// Reticulum TCP server on lwIP sockets, no Arduino layer.
// Same HDLC-style framing as TcpClientInterface, so Sideband, Columba, NomadNet and Python
// Reticulum connect to it as an ordinary "TCP Client Interface".
//
// Each connected client gets its own Reticulum interface (a TcpServerClient slot), as Python
// Reticulum's TCPServerInterface does by spawning one interface per client. That is what lets
// the transport node route between two clients and between a client and the mesh. The slots
// are created once and registered with Transport up front; a slot is online while a client
// is attached to it.
//
// TcpServer owns the listening socket. It is bound to the address of ONE network interface
// (the 2.4 GHz access point), so the server is not offered on the HaLow side.
#pragma once
#include <microReticulum/Interface.h>
#include <microReticulum/Bytes.h>
#include <microReticulum/Log.h>
#include <string>
#include <stdint.h>

class TcpServerClient : public RNS::InterfaceImpl {
public:
	TcpServerClient(const char* name);
	virtual ~TcpServerClient();
	virtual bool start();
	virtual void stop();
	virtual void loop();
	bool connected() const { return _sock >= 0; }
	void attach(int sock, const char* peer);
	uint32_t rx_frames() const { return _rx_frames; }
	uint32_t tx_frames() const { return _tx_frames; }
	virtual inline std::string toString() const { return "TcpServerClient[" + _peer + "]"; }
protected:
	virtual bool send_outgoing(const RNS::Bytes& data);
private:
	static const uint16_t HW_MTU = 1064;
	void drop(const char* why);
	bool write_all(const uint8_t* buf, size_t len);
	void deframe(uint8_t byte);
	std::string _peer;
	int _sock = -1;
	uint32_t _rx_frames = 0;
	uint32_t _tx_frames = 0;
	bool _in_frame = false;
	bool _escape = false;
	bool _truncated = false;
	uint16_t _rxlen = 0;
	uint8_t _rxbuf[HW_MTU];
	uint8_t _frame_buf[HW_MTU * 2 + 4];
};

class TcpServer {
public:
	static const int MAX_SLOTS = 4;
	// ifkey: esp_netif key of the interface to listen on, for example "WIFI_AP_DEF".
	TcpServer(const char* ifkey, uint16_t port);
	void add_slot(TcpServerClient* slot);
	// Call often from the Reticulum task. Opens the listener once the interface has an
	// address, and hands each new connection to a free slot. Never blocks.
	void poll();
	bool listening() const { return _lsock >= 0; }
	int clients() const;
	uint32_t tx_frames() const;
	uint32_t rx_frames() const;
	// True once after each new client, so the caller can announce to it straight away.
	bool take_new_client() { bool n = _new_client; _new_client = false; return n; }
private:
	bool try_listen();
	std::string _ifkey;
	uint16_t _port;
	int _lsock = -1;
	uint64_t _next_listen_ms = 0;
	bool _new_client = false;
	int _nslots = 0;
	TcpServerClient* _slots[MAX_SLOTS];
};
