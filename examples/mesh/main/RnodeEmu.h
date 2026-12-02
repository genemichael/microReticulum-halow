// RNode emulation, host side of the KISS protocol. No radio behind it: the settings an app
// sends (frequency, bandwidth, spreading factor, coding rate, power) are stored and reported
// back exactly as set, and change nothing. Packets the app sends are handed to on_packet();
// send_packet() frames a packet for the app. Plain C++, no platform calls, so the same file
// runs on the board and in the host test.
//
// Protocol values read from Python Reticulum 1.5.4, RNS/Interfaces/RNodeInterface.py.
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <functional>

class RnodeEmu {
public:
	static const size_t MAX_PACKET = 508;           // RNodeInterface.HW_MTU
	static const uint8_t FW_MAJ = 1, FW_MIN = 86;   // reported firmware version; apps need 1.52 or later

	std::function<void(const uint8_t*, size_t)> write;      // bytes to the app
	std::function<void(const uint8_t*, size_t)> on_packet;  // a Reticulum packet from the app

	bool radio_on() const { return _state == 1; }
	uint32_t frequency() const { return _freq; }
	uint32_t bandwidth() const { return _bw; }
	uint8_t sf() const { return _sf; }
	uint8_t cr() const { return _cr; }
	uint8_t txpower() const { return _txp; }
	uint32_t rx_packets() const { return _rx_packets; }
	uint32_t tx_packets() const { return _tx_packets; }
	// The bitrate an app works out from the settings (same formula as RNodeInterface.updateBitrate).
	uint32_t bitrate() const {
		if (_sf == 0 || _cr == 0 || _bw == 0) return 0;
		double v = _sf * ((4.0 / _cr) / ((double)(1u << _sf) / (_bw / 1000.0))) * 1000.0;
		return (uint32_t)v;
	}

	// The link to the app went away: forget the session, the next app starts clean.
	void reset() { _in_frame = false; _escape = false; _cmd = CMD_UNKNOWN; _len = 0; _state = 0; }

	// Bytes from the app, in any chunking.
	void feed(const uint8_t* data, size_t len) {
		for (size_t i = 0; i < len; i++) {
			uint8_t b = data[i];
			if (b == FEND) {
				if (_in_frame && _cmd != CMD_UNKNOWN) end_frame();
				_in_frame = true; _cmd = CMD_UNKNOWN; _len = 0; _escape = false; _overflow = false;
				continue;
			}
			if (!_in_frame) continue;
			if (_cmd == CMD_UNKNOWN) { _cmd = b; continue; }
			if (b == FESC) { _escape = true; continue; }
			if (_escape) {
				if (b == TFEND) b = FEND; else if (b == TFESC) b = FESC;
				_escape = false;
			}
			if (_len < sizeof(_buf)) _buf[_len++] = b; else _overflow = true;
		}
	}

	// A Reticulum packet for the app. False when no app has switched the radio on, or it is too big.
	bool send_packet(const uint8_t* data, size_t len) {
		if (!radio_on() || len == 0 || len > MAX_PACKET || !write) return false;
		frame(CMD_DATA, data, len);
		_tx_packets++;
		return true;
	}

private:
	enum : uint8_t {
		FEND = 0xC0, FESC = 0xDB, TFEND = 0xDC, TFESC = 0xDD,
		CMD_DATA = 0x00, CMD_FREQUENCY = 0x01, CMD_BANDWIDTH = 0x02, CMD_TXPOWER = 0x03, CMD_SF = 0x04,
		CMD_CR = 0x05, CMD_RADIO_STATE = 0x06, CMD_RADIO_LOCK = 0x07, CMD_DETECT = 0x08, CMD_LEAVE = 0x0A,
		CMD_ST_ALOCK = 0x0B, CMD_LT_ALOCK = 0x0C, CMD_READY = 0x0F, CMD_STAT_BAT = 0x27, CMD_RANDOM = 0x40,
		CMD_PLATFORM = 0x48, CMD_MCU = 0x49, CMD_FW_VERSION = 0x50, CMD_RESET = 0x55, CMD_UNKNOWN = 0xFE,
		DETECT_REQ = 0x73, DETECT_RESP = 0x46, PLATFORM_ESP32 = 0x80, MCU_ESP32 = 0x81, STATE_ASK = 0xFF,
	};

	void frame(uint8_t cmd, const uint8_t* data, size_t len) {
		// Worst case every byte is escaped. One write per frame keeps a frame in one piece for the sender.
		uint8_t out[2 * MAX_PACKET + 3];
		size_t n = 0;
		out[n++] = FEND; out[n++] = cmd;
		for (size_t i = 0; i < len && n + 3 < sizeof(out); i++) {
			if (data[i] == FEND) { out[n++] = FESC; out[n++] = TFEND; }
			else if (data[i] == FESC) { out[n++] = FESC; out[n++] = TFESC; }
			else out[n++] = data[i];
		}
		out[n++] = FEND;
		if (write) write(out, n);
	}
	void reply1(uint8_t cmd, uint8_t v) { frame(cmd, &v, 1); }
	void reply32(uint8_t cmd, uint32_t v) {
		uint8_t b[4] = { (uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v };
		frame(cmd, b, 4);
	}
	static uint32_t be32(const uint8_t* b) { return ((uint32_t)b[0] << 24) | ((uint32_t)b[1] << 16) | ((uint32_t)b[2] << 8) | b[3]; }

	void end_frame() {
		switch (_cmd) {
			case CMD_DATA:
				if (!_overflow && _len > 0 && _len <= MAX_PACKET && radio_on()) {
					_rx_packets++;
					if (on_packet) on_packet(_buf, _len);
				}
				break;
			case CMD_DETECT:
				if (_len == 1 && _buf[0] == DETECT_REQ) reply1(CMD_DETECT, DETECT_RESP);
				break;
			case CMD_FW_VERSION: { uint8_t v[2] = { FW_MAJ, FW_MIN }; frame(CMD_FW_VERSION, v, 2); break; }
			case CMD_PLATFORM: reply1(CMD_PLATFORM, PLATFORM_ESP32); break;
			case CMD_MCU: reply1(CMD_MCU, MCU_ESP32); break;
			// Radio settings: kept and reported back as set. A zero value is a query.
			case CMD_FREQUENCY: if (_len == 4) { uint32_t v = be32(_buf); if (v) _freq = v; reply32(CMD_FREQUENCY, _freq); } break;
			case CMD_BANDWIDTH: if (_len == 4) { uint32_t v = be32(_buf); if (v) _bw = v; reply32(CMD_BANDWIDTH, _bw); } break;
			case CMD_TXPOWER: if (_len == 1) { if (_buf[0] != 0xFF) _txp = _buf[0]; reply1(CMD_TXPOWER, _txp); } break;
			case CMD_SF: if (_len == 1) { if (_buf[0] != 0xFF) _sf = _buf[0]; reply1(CMD_SF, _sf); } break;
			case CMD_CR: if (_len == 1) { if (_buf[0] != 0xFF) _cr = _buf[0]; reply1(CMD_CR, _cr); } break;
			case CMD_ST_ALOCK: if (_len == 2) frame(CMD_ST_ALOCK, _buf, 2); break;
			case CMD_LT_ALOCK: if (_len == 2) frame(CMD_LT_ALOCK, _buf, 2); break;
			case CMD_RADIO_STATE:
				if (_len == 1) { if (_buf[0] != STATE_ASK) _state = _buf[0] ? 1 : 0; reply1(CMD_RADIO_STATE, _state); }
				break;
			case CMD_LEAVE: _state = 0; break;
			default: break;   // display, framebuffer, ROM, battery, Bluetooth control: no answer
		}
	}

	bool _in_frame = false, _escape = false, _overflow = false;
	uint8_t _cmd = CMD_UNKNOWN;
	uint8_t _buf[MAX_PACKET + 8];
	size_t _len = 0;
	uint32_t _freq = 0, _bw = 0;
	uint8_t _txp = 0, _sf = 0, _cr = 0, _state = 0;
	uint32_t _rx_packets = 0, _tx_packets = 0;
};
