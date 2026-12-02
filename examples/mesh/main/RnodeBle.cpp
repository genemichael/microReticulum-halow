// SPDX-License-Identifier: GPL-3.0-or-later
//
// The board seen as an RNode over Bluetooth LE, so a phone app that can use an RNode
// (Sideband, Columba, Ratspeak) can use this board with no change to the app.
//
// What the app sees: the Nordic UART service an RNode offers, a device named "RNode XXXX",
// pairing with a six-digit PIN, and the RNode KISS protocol (RnodeEmu.h). What is behind it:
// no LoRa radio. The radio settings the app sends are kept and reported back, nothing more.
// Packets go between the app and this node's Reticulum transport, which carries them on HaLow.
//
// Pairing: the board has no display, so the PIN is fixed (CONFIG_RNS_BLE_PIN). A phone that
// is not already paired can pair only for CONFIG_RNS_BLE_PAIR_WINDOW_S seconds after the
// button is held 5 s and released. A phone already paired reconnects at any time.
//
// Threads: NimBLE calls back on its own task. Bytes written by the phone go into a stream
// buffer there and are taken out on the Reticulum task in loop(), so the library is only ever
// entered from its own task. Notifications to the phone are sent from the Reticulum task.
#include "sdkconfig.h"
#include "node.h"
#include "RnodeBle.h"

#ifdef CONFIG_RNS_BLE_RNODE
#include "RnodeEmu.h"
#include <microReticulum/Utilities/OS.h>
#include <atomic>
#include <string.h>
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/stream_buffer.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "host/ble_hs.h"
#include "host/ble_store.h"
#include "host/util/util.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"

extern "C" void ble_store_config_init(void);

#define printf node_printf

using namespace RNS;

// Nordic UART service, as RNode firmware and RNS/Interfaces/RNodeInterface.py use it.
static const ble_uuid128_t UUID_SVC = BLE_UUID128_INIT(0x9E, 0xCA, 0xDC, 0x24, 0x0E, 0xE5, 0xA9, 0xE0, 0x93, 0xF3, 0xA3, 0xB5, 0x01, 0x00, 0x40, 0x6E);
static const ble_uuid128_t UUID_RX  = BLE_UUID128_INIT(0x9E, 0xCA, 0xDC, 0x24, 0x0E, 0xE5, 0xA9, 0xE0, 0x93, 0xF3, 0xA3, 0xB5, 0x02, 0x00, 0x40, 0x6E);
static const ble_uuid128_t UUID_TX  = BLE_UUID128_INIT(0x9E, 0xCA, 0xDC, 0x24, 0x0E, 0xE5, 0xA9, 0xE0, 0x93, 0xF3, 0xA3, 0xB5, 0x03, 0x00, 0x40, 0x6E);

static StreamBufferHandle_t s_rx;                       // phone -> Reticulum task
static std::atomic<uint16_t> s_conn{BLE_HS_CONN_HANDLE_NONE};
static std::atomic<bool> s_encrypted{false}, s_subscribed{false}, s_synced{false};
static std::atomic<uint16_t> s_mtu{23};
static std::atomic<uint32_t> s_session{0};              // counts connections, so loop() sees a new one
static std::atomic<uint32_t> s_rx_dropped{0};
static std::atomic<int64_t> s_pair_until_us{0};
static uint16_t s_tx_handle;
static uint8_t s_addr_type;
static char s_name[16] = "RNode";
static struct ble_gatt_chr_def s_chrs[3];
static struct ble_gatt_svc_def s_svcs[2];

static bool pairing_open() { return esp_timer_get_time() < s_pair_until_us.load(); }

static void advertise();

static int chr_access(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt* ctxt, void* arg) {
	(void)attr; (void)arg; (void)conn;
	if (ctxt->op != BLE_GATT_ACCESS_OP_WRITE_CHR) return BLE_ATT_ERR_UNLIKELY;
	uint8_t buf[600];
	uint16_t len = 0;
	if (ble_hs_mbuf_to_flat(ctxt->om, buf, sizeof(buf), &len) != 0) return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
	if (xStreamBufferSend(s_rx, buf, len, 0) != len) s_rx_dropped++;
	return 0;
}

static int gap_event(struct ble_gap_event* ev, void* arg) {
	(void)arg;
	struct ble_gap_conn_desc desc;
	switch (ev->type) {
		case BLE_GAP_EVENT_CONNECT:
			if (ev->connect.status == 0) {
				s_encrypted = false; s_subscribed = false; s_mtu = 23;
				s_conn = ev->connect.conn_handle;
				s_session++;
				printf("BLE: phone connected\n");
				// Ask for an encrypted link. A paired phone answers with its stored key; a new one is asked for the PIN.
				ble_gap_security_initiate(ev->connect.conn_handle);
			} else {
				advertise();
			}
			return 0;
		case BLE_GAP_EVENT_DISCONNECT:
			printf("BLE: phone disconnected, reason %d\n", ev->disconnect.reason);
			s_conn = BLE_HS_CONN_HANDLE_NONE; s_encrypted = false; s_subscribed = false;
			s_session++;
			advertise();
			return 0;
		case BLE_GAP_EVENT_ADV_COMPLETE:
			advertise();
			return 0;
		case BLE_GAP_EVENT_ENC_CHANGE:
			if (ev->enc_change.status == 0 && ble_gap_conn_find(ev->enc_change.conn_handle, &desc) == 0) {
				s_encrypted = desc.sec_state.encrypted;
				printf("BLE: link encrypted=%d bonded=%d\n", (int)desc.sec_state.encrypted, (int)desc.sec_state.bonded);
			} else {
				printf("BLE: encryption failed, status %d\n", ev->enc_change.status);
			}
			return 0;
		case BLE_GAP_EVENT_PASSKEY_ACTION:
			// Only a phone that is not paired yet gets here.
			if (!pairing_open()) {
				printf("BLE: pairing refused, pairing mode is off (hold the button 5 s)\n");
				ble_gap_terminate(ev->passkey.conn_handle, BLE_ERR_REM_USER_CONN_TERM);
				return 0;
			}
			if (ev->passkey.params.action == BLE_SM_IOACT_DISP) {
				struct ble_sm_io io;
				memset(&io, 0, sizeof(io));
				io.action = BLE_SM_IOACT_DISP;
				io.passkey = CONFIG_RNS_BLE_PIN;
				int rc = ble_sm_inject_io(ev->passkey.conn_handle, &io);
				printf("BLE: pairing, PIN given to the stack (rc %d)\n", rc);
			}
			return 0;
		case BLE_GAP_EVENT_REPEAT_PAIRING:
			// The phone forgot its key and pairs again. Allowed only in pairing mode.
			if (!pairing_open()) return BLE_GAP_REPEAT_PAIRING_IGNORE;
			if (ble_gap_conn_find(ev->repeat_pairing.conn_handle, &desc) == 0) ble_store_util_delete_peer(&desc.peer_id_addr);
			return BLE_GAP_REPEAT_PAIRING_RETRY;
		case BLE_GAP_EVENT_SUBSCRIBE:
			if (ev->subscribe.attr_handle == s_tx_handle) s_subscribed = ev->subscribe.cur_notify;
			return 0;
		case BLE_GAP_EVENT_MTU:
			s_mtu = ev->mtu.value;
			return 0;
		default:
			return 0;
	}
}

static void advertise() {
	if (!s_synced || s_conn.load() != BLE_HS_CONN_HANDLE_NONE) return;
	struct ble_hs_adv_fields f;
	memset(&f, 0, sizeof(f));
	f.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
	f.name = (const uint8_t*)s_name;
	f.name_len = strlen(s_name);
	f.name_is_complete = 1;
	ble_gap_adv_set_fields(&f);
	struct ble_hs_adv_fields r;
	memset(&r, 0, sizeof(r));
	r.uuids128 = &UUID_SVC;
	r.num_uuids128 = 1;
	r.uuids128_is_complete = 1;
	ble_gap_adv_rsp_set_fields(&r);
	struct ble_gap_adv_params p;
	memset(&p, 0, sizeof(p));
	p.conn_mode = BLE_GAP_CONN_MODE_UND;
	p.disc_mode = BLE_GAP_DISC_MODE_GEN;
	int rc = ble_gap_adv_start(s_addr_type, NULL, BLE_HS_FOREVER, &p, gap_event, NULL);
	if (rc != 0 && rc != BLE_HS_EALREADY) printf("BLE: advertising did not start, rc %d\n", rc);
}

static void on_sync() {
	ble_hs_util_ensure_addr(0);
	if (ble_hs_id_infer_auto(0, &s_addr_type) != 0) { printf("BLE: no address\n"); return; }
	uint8_t a[6] = {0};
	ble_hs_id_copy_addr(s_addr_type, a, NULL);
	snprintf(s_name, sizeof(s_name), "RNode %02X%02X", a[1], a[0]);
	ble_svc_gap_device_name_set(s_name);
	s_synced = true;
	printf("BLE: ready as \"%s\". New phones can pair only in pairing mode (hold the button 5 s)\n", s_name);
	advertise();
}

static void host_task(void* arg) {
	(void)arg;
	nimble_port_run();
	nimble_port_freertos_deinit();
}

static bool ble_start() {
	s_rx = xStreamBufferCreate(4096, 1);
	if (s_rx == NULL) return false;
	esp_err_t err = nimble_port_init();
	if (err != ESP_OK) { printf("BLE: stack did not start, error %d\n", (int)err); return false; }
	ble_hs_cfg.sync_cb = on_sync;
	ble_hs_cfg.store_status_cb = ble_store_util_status_rr;
	ble_hs_cfg.sm_io_cap = BLE_HS_IO_DISPLAY_ONLY;   // "this device shows a PIN": the phone asks its user to type it
	ble_hs_cfg.sm_bonding = 1;
	ble_hs_cfg.sm_mitm = 1;
	ble_hs_cfg.sm_sc = 1;
	ble_hs_cfg.sm_our_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
	ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;

	memset(s_chrs, 0, sizeof(s_chrs));
	s_chrs[0].uuid = &UUID_RX.u;       // phone writes here; refused until the link is encrypted
	s_chrs[0].access_cb = chr_access;
	s_chrs[0].flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP | BLE_GATT_CHR_F_WRITE_ENC | BLE_GATT_CHR_F_WRITE_AUTHEN;
	s_chrs[1].uuid = &UUID_TX.u;       // board notifies here; sent only on an encrypted link (see notify())
	s_chrs[1].access_cb = chr_access;
	s_chrs[1].flags = BLE_GATT_CHR_F_NOTIFY;
	s_chrs[1].val_handle = &s_tx_handle;
	memset(s_svcs, 0, sizeof(s_svcs));
	s_svcs[0].type = BLE_GATT_SVC_TYPE_PRIMARY;
	s_svcs[0].uuid = &UUID_SVC.u;
	s_svcs[0].characteristics = s_chrs;

	ble_svc_gap_init();
	ble_svc_gatt_init();
	if (ble_gatts_count_cfg(s_svcs) != 0 || ble_gatts_add_svcs(s_svcs) != 0) { printf("BLE: service not registered\n"); return false; }
	ble_store_config_init();
	nimble_port_freertos_init(host_task);
	return true;
}

// Bytes to the phone, cut to what one notification carries. Called on the Reticulum task.
static void notify(const uint8_t* data, size_t len) {
	uint16_t conn = s_conn.load();
	if (conn == BLE_HS_CONN_HANDLE_NONE || !s_subscribed || !s_encrypted) return;
	size_t chunk = s_mtu.load() > 3 ? (size_t)(s_mtu.load() - 3) : 20;
	for (size_t off = 0; off < len; ) {
		size_t n = len - off < chunk ? len - off : chunk;
		int rc = BLE_HS_ENOMEM;
		for (int tries = 0; tries < 50 && (rc == BLE_HS_ENOMEM || rc == BLE_HS_EBUSY); tries++) {
			struct os_mbuf* om = ble_hs_mbuf_from_flat(data + off, n);
			rc = om ? ble_gatts_notify_custom(conn, s_tx_handle, om) : BLE_HS_ENOMEM;
			if (rc == BLE_HS_ENOMEM || rc == BLE_HS_EBUSY) vTaskDelay(pdMS_TO_TICKS(10));   // the stack is out of buffers: let it send
		}
		if (rc != 0) return;   // link gone or stuck: the rest of this frame is lost, the app's KISS reader resyncs on the next one
		off += n;
	}
}

class RnodeBleImpl : public InterfaceImpl {
public:
	RnodeBleImpl() : InterfaceImpl("RnodeBle") {
		_IN = true; _OUT = true; _HW_MTU = RnodeEmu::MAX_PACKET; _FIXED_MTU = true; _bitrate = 37500; _online = false;
		_emu.write = [](const uint8_t* d, size_t n) { notify(d, n); };
		_emu.on_packet = [this](const uint8_t* d, size_t n) {
			Bytes data(d, n);
			try { InterfaceImpl::handle_incoming(data); }
			catch (const std::exception& e) { printf("BLE: handle_incoming: %s\n", e.what()); }
		};
	}
	virtual bool start() { _online = ble_start(); return _online; }
	virtual void stop() { _online = false; }
	virtual void loop() {
		if (!_online) return;
		uint32_t session = s_session.load();
		if (session != _session) {      // a phone came or went: the next one starts clean
			_session = session;
			_emu.reset();
			xStreamBufferReset(s_rx);
			_was_on = false;
		}
		uint8_t buf[512];
		for (int i = 0; i < 8; i++) {
			size_t n = xStreamBufferReceive(s_rx, buf, sizeof(buf), 0);
			if (n == 0) break;
			_emu.feed(buf, n);
		}
		if (!_was_on && _emu.radio_on()) {
			_was_on = true;
			if (_emu.bitrate()) _bitrate = _emu.bitrate();
			printf("BLE: app switched the radio on: %u Hz, bandwidth %u, SF %u, CR %u, %u dBm. Stored and reported back; not used. App works to %u bit/s\n",
				(unsigned)_emu.frequency(), (unsigned)_emu.bandwidth(), (unsigned)_emu.sf(), (unsigned)_emu.cr(), (unsigned)_emu.txpower(), (unsigned)_emu.bitrate());
		}
	}
	virtual inline std::string toString() const { return "RnodeBle"; }
	RnodeEmu _emu;
protected:
	virtual bool send_outgoing(const Bytes& data) { return _emu.send_packet(data.data(), data.size()); }
private:
	uint32_t _session = 0;
	bool _was_on = false;
};

static RnodeBleImpl* s_impl;

RNS::InterfaceImpl* rnode_ble_create() {
	// Never both radios on 2.4 GHz: a setup session has the access point up, so Bluetooth stays off for that start.
	if (node_setup_session()) { printf("BLE: off for this start (setup session, access point is up)\n"); return nullptr; }
	if (s_impl == nullptr) s_impl = new RnodeBleImpl();
	return s_impl;
}

void rnode_ble_status(char* out, size_t max) {
	snprintf(out, max, "ble_conn=%d ble_enc=%d ble_sub=%d ble_radio=%d ble_rx=%u ble_tx=%u ble_drop=%u ble_pairing=%d internal_free=%u internal_min=%u internal_largest=%u",
		(int)(s_conn.load() != BLE_HS_CONN_HANDLE_NONE), (int)s_encrypted.load(), (int)s_subscribed.load(),
		s_impl ? (int)s_impl->_emu.radio_on() : 0, s_impl ? (unsigned)s_impl->_emu.rx_packets() : 0u,
		s_impl ? (unsigned)s_impl->_emu.tx_packets() : 0u, (unsigned)s_rx_dropped.load(), (int)pairing_open(),
		(unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL), (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
		(unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
}

extern "C" void node_ble_pairing_open(void) {
	s_pair_until_us = esp_timer_get_time() + (int64_t)CONFIG_RNS_BLE_PAIR_WINDOW_S * 1000000LL;
	printf("BLE: pairing mode on for %d s\n", CONFIG_RNS_BLE_PAIR_WINDOW_S);
}

#else   // CONFIG_RNS_BLE_RNODE

RNS::InterfaceImpl* rnode_ble_create() { return nullptr; }
void rnode_ble_status(char* out, size_t max) { if (max) out[0] = 0; }
extern "C" void node_ble_pairing_open(void) { node_printf("BLE: this image has no Bluetooth\n"); }

#endif
