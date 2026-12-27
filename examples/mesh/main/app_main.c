/*
 * mesh — 802.11s secured mesh point on an MM6108.
 *
 * Brings up a single 802.11s mesh interface, joins the mesh, pins a static IP, and
 * logs its established peers. Peering (MPM), authentication (SAE), key exchange
 * (AMPE), data encryption (CCMP), multi-hop forwarding and HWMP path selection all
 * happen inside morselib — a peer link forms on its own as soon as a neighbour
 * running the same Mesh ID on the same channel is heard.
 *
 * One binary runs on every node. Each derives a unique mesh MAC from its own ESP32
 * efuse MAC and a static IP host octet from that MAC, so the same image scales to as
 * many boards as you flash it to, and interoperates with a Linux 802.11s node.
 *
 * Two runtime options are exposed in menuconfig:
 *   EXAMPLE_MESH_AMPDU   A-MPDU aggregation (must be set before the vif comes up)
 *   EXAMPLE_MESH_LEAF    leaf / single-hop mode: peer, but never relay for others
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "driver/gpio.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_system.h"
#include "nvs_flash.h"
#include "nvs.h"
#include "sdkconfig.h"
#include "node.h"
#ifdef CONFIG_PM_ENABLE
#include "esp_pm.h"
#endif

#include "mmhalow.h"
#include "mmwlan.h"
#include "umac/mesh/umac_mesh.h"

#define MESH_MAX_PLINKS  CONFIG_EXAMPLE_MESH_MAX_PLINKS
#define MESH_IPV4_PREFIX CONFIG_EXAMPLE_MESH_IPV4_PREFIX
#define MESH_NETMASK     "255.255.255.0"

#define HEARTBEAT_S 5

static const char *TAG = "mesh";

/* This node's mesh MAC, derived from the ESP32 efuse MAC so it is unique per board. */
static uint8_t g_mesh_mac[6];

/* Read-only accessor exported by morselib: 1 = the firmware advertises the A-MPDU
 * capability on this vif, 0 = it does not, -1 = not yet initialised. */
extern int mmwlan_ampdu_capability_advertised(void);

/*
 * Pin a static mesh IP once the interface is up. A plain mesh has no DHCP server, so
 * every node addresses itself; the host octet comes from the mesh MAC to keep one
 * binary running unmodified on every board.
 */
static void mesh_net_task(void *arg)
{
    (void)arg;

    esp_netif_t *netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    if (netif == NULL)
    {
        ESP_LOGE(TAG, "mesh netif not found");
        vTaskDelete(NULL);
        return;
    }

    for (int i = 0; i < 60 && !esp_netif_is_netif_up(netif); i++)
    {
        vTaskDelay(pdMS_TO_TICKS(500));
    }
    vTaskDelay(pdMS_TO_TICKS(500));

    esp_netif_dhcpc_stop(netif);

    /*
     * The mesh vif transmits using g_mesh_mac, so the netif (and therefore ARP) has to
     * use the same address. If L2 and L3 disagree, peers learn our IP against the wrong
     * MAC and their replies never reach the mesh interface.
     */
    esp_netif_set_mac(netif, g_mesh_mac);

    char ipbuf[20];
    /*
     * Host octet. The original used only the last MAC byte, and two boards from one
     * batch can share it (seen on two boards, which then took the same address).
     * XOR the last three bytes instead, or use the fixed value from configuration.
     */
    unsigned host_octet = CONFIG_EXAMPLE_MESH_HOST_OCTET;
    if (host_octet == 0) {
        host_octet = 100u + ((g_mesh_mac[3] ^ g_mesh_mac[4] ^ g_mesh_mac[5]) & 0x3fu);
    }
    snprintf(ipbuf, sizeof(ipbuf), MESH_IPV4_PREFIX "%u", host_octet);

    esp_netif_ip_info_t ip = { 0 };
    ip.ip.addr = esp_ip4addr_aton(ipbuf);
    ip.netmask.addr = esp_ip4addr_aton(MESH_NETMASK);
    ip.gw.addr = 0;   /* flat single subnet: a plain mesh node has no gateway */
    ESP_ERROR_CHECK(esp_netif_set_ip_info(netif, &ip));

    ESP_LOGI(TAG, "static IP %s/24 (netif up=%d)", ipbuf, (int)esp_netif_is_netif_up(netif));
    ESP_LOGI(TAG, "ping any other node on this mesh at " MESH_IPV4_PREFIX "<100 + ((mac[3]^mac[4]^mac[5]) & 0x3f)>");

    vTaskDelete(NULL);
}

/* Why the board last restarted, in plain words. */
static const char *reset_reason_name(esp_reset_reason_t r)
{
    switch (r)
    {
    case ESP_RST_POWERON:   return "power-on";
    case ESP_RST_EXT:       return "reset-pin";
    case ESP_RST_SW:        return "software-restart";
    case ESP_RST_PANIC:     return "crash";
    case ESP_RST_INT_WDT:   return "interrupt-watchdog";
    case ESP_RST_TASK_WDT:  return "task-watchdog";
    case ESP_RST_WDT:       return "other-watchdog";
    case ESP_RST_DEEPSLEEP: return "deep-sleep-wake";
    case ESP_RST_BROWNOUT:  return "low-voltage";
    case ESP_RST_SDIO:      return "sdio";
    case ESP_RST_USB:       return "usb";
    case ESP_RST_JTAG:      return "jtag";
    default:                return "unknown";
    }
}

/* Restart on purpose, leaving a note in flash saying why. The note is read and cleared at the next start. */
void node_restart(const char *why)
{
    nvs_handle_t h;
    if (nvs_open("rns", NVS_READWRITE, &h) == ESP_OK)
    {
        if (nvs_set_str(h, "why", why) == ESP_OK)
        {
            (void)nvs_commit(h);
        }
        nvs_close(h);
    }
    ESP_LOGE(TAG, "restarting on purpose: %s", why);
    vTaskDelay(pdMS_TO_TICKS(200));
    esp_restart();
}

/*
 * Restart when the HaLow radio chip stops answering.
 *
 * Seen 2026-12-02: the MM6108 stops answering, every peer's beacons stop, and about 90 s later
 * the driver's health check fails. The driver then asks for a chip restart by calling
 * mmdrv_host_hw_restart_required(), but its restart path only restores scan and station state.
 * It has nothing for the mesh interface, so the board stayed up and deaf until it was
 * power-cycled, once for seventeen minutes. The driver calls the same function when the chip
 * reports that it has stopped.
 *
 * The call is caught at link time (-Wl,--wrap in CMakeLists.txt) so the driver source is not
 * changed. The driver library is built with its internal names prefixed "mmint_", so that is
 * the name caught. The restart is done from a task of its own: the caller is a driver task with a
 * small stack, and node_restart() writes to flash.
 */
extern void __real_mmint_mmdrv_host_hw_restart_required(void);
static void halow_hung_task(void *arg)
{
    (void)arg;
    node_restart("halow-radio-hung");
}
void __wrap_mmint_mmdrv_host_hw_restart_required(void)
{
#ifdef CONFIG_RNS_RESTART_ON_RADIO_HANG
    static bool asked;
    if (asked)
    {
        return;
    }
    asked = true;
    ESP_LOGE(TAG, "the HaLow radio chip has stopped answering: restarting the board");
    if (xTaskCreate(halow_hung_task, "halowrst", 4096, NULL, 5, NULL) != pdPASS)
    {
        esp_restart();
    }
#else
    __real_mmint_mmdrv_host_hw_restart_required();
#endif
}

/* The note left by node_restart(), if any. Cleared once read. */
static char g_restart_note[40] = "";
static void read_restart_note(void)
{
    nvs_handle_t h;
    size_t len = sizeof(g_restart_note);
    if (nvs_open("rns", NVS_READWRITE, &h) != ESP_OK)
    {
        return;
    }
    if (nvs_get_str(h, "why", g_restart_note, &len) == ESP_OK)
    {
        (void)nvs_erase_key(h, "why");
        (void)nvs_commit(h);
    }
    else
    {
        g_restart_note[0] = 0;
    }
    nvs_close(h);
}

/* Count of starts, kept in flash (NVS namespace "rns", key "boots"). One small write per start. */
static uint32_t count_this_boot(void)
{
    nvs_handle_t h;
    uint32_t boots = 0;
    if (nvs_open("rns", NVS_READWRITE, &h) != ESP_OK)
    {
        return 0;
    }
    (void)nvs_get_u32(h, "boots", &boots);
    boots++;
    if (nvs_set_u32(h, "boots", boots) == ESP_OK)
    {
        (void)nvs_commit(h);
    }
    nvs_close(h);
    return boots;
}

/* local change: debug log level references mm_hexdump, which the ESP build does not provide. */
void mm_hexdump(char level, const char *function, unsigned line_number, const char *title,
                const uint8_t *buf, size_t len)
{
    (void)level; (void)function; (void)line_number; (void)title; (void)buf; (void)len;
}

void app_main(void)
{
    ESP_LOGI(TAG, "=== 802.11s secured mesh point ===");

    /* If the settings area in flash is full or from another layout, clear it and start again
     * rather than stopping at every start. This also clears a stored identity. */
    esp_err_t nvs_err = nvs_flash_init();
    if (nvs_err == ESP_ERR_NVS_NO_FREE_PAGES || nvs_err == ESP_ERR_NVS_NEW_VERSION_FOUND)
    {
        ESP_LOGW(TAG, "settings area unusable (%s): erasing it, stored identity is lost", esp_err_to_name(nvs_err));
        ESP_ERROR_CHECK(nvs_flash_erase());
        nvs_err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(nvs_err);
    node_log_init();   /* from here on, log lines are also kept for the settings page */

    /* Why this start happened. Also repeated in every heartbeat line, because nobody is
     * watching the console at the moment an outdoor board restarts. */
    const esp_reset_reason_t reset_reason = esp_reset_reason();
    const uint32_t boots = count_this_boot();
    read_restart_note();
    ESP_LOGW(TAG, "start number %" PRIu32 ", reason for this restart: %s (code %d)%s%s",
             boots, reset_reason_name(reset_reason), (int)reset_reason,
             g_restart_note[0] ? ", note: " : "", g_restart_note);

#ifdef CONFIG_PM_ENABLE
    /* Processor clock drops from 160 to 80 MHz whenever every task is waiting, and returns to
     * 160 MHz on the next interrupt. No sleep modes. 80 MHz keeps the peripheral clock
     * unchanged, so SPI to the radio and the timers run as before. */
    esp_pm_config_t pm = { .max_freq_mhz = 160, .min_freq_mhz = 80, .light_sleep_enable = false };
    esp_err_t pm_err = esp_pm_configure(&pm);
    ESP_LOGI(TAG, "processor clock scaling 160/80 MHz when idle: %s", pm_err == ESP_OK ? "on" : esp_err_to_name(pm_err));
#else
    ESP_LOGI(TAG, "processor clock scaling: off (fixed %d MHz)", CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ);
#endif
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    ESP_ERROR_CHECK(esp_netif_init());

    /*
     * A unique mesh MAC per board: the ESP32 efuse MAC with the locally-administered
     * bit set. The MM6108's own factory MAC cannot be used here — it is shared across
     * modules, so two boards would collide on the air.
     */
    esp_read_mac(g_mesh_mac, ESP_MAC_WIFI_STA);
    g_mesh_mac[0] = (g_mesh_mac[0] | 0x02) & 0xFE;

    /* local change, RC32-68 only: quiet the radio IRQ pin left armed by a software
     * restart (LESSONS radio item 3), then switch the HaLow 3.3 V regulator on (GPIO3). */
    gpio_reset_pin(14);
    gpio_set_direction(14, GPIO_MODE_INPUT);
    gpio_reset_pin(3);
    gpio_set_direction(3, GPIO_MODE_OUTPUT);
    gpio_set_level(3, 1);
    vTaskDelay(pdMS_TO_TICKS(100));

    node_cfg_init();   /* saved settings, and whether the button asked for a setup session */
    extern void rns_ap_start(void); rns_ap_start();   /* 2.4 GHz access point, in companion mode or a setup session */
    node_portal_start();                              /* settings page on the access point */
    node_button_start();

    mmhalow_init(NULL);
    mmhalow_print_version_info();

    /*
     * A-MPDU aggregation. mmwlan_set_ampdu_enabled() may only be called while MMWLAN is
     * inactive, so this has to happen before the mesh interface is started. Aggregation
     * is assembled by the MM6108 firmware; each peer negotiates it over an ADDBA
     * handshake once the link is up.
     */
#if CONFIG_EXAMPLE_MESH_AMPDU
    const bool want_ampdu = true;
#else
    const bool want_ampdu = false;
#endif
    enum mmwlan_status ampdu = mmwlan_set_ampdu_enabled(want_ampdu);
    if (ampdu == MMWLAN_SUCCESS)
    {
        ESP_LOGI(TAG, "A-MPDU aggregation %s", want_ampdu ? "enabled" : "disabled");
    }
    else
    {
        /* Check this rather than only logging it. The call returns MMWLAN_UNAVAILABLE
         * unless the connection state is MMWLAN_STA_DISABLED, and aggregation defaults
         * to ENABLED — so a failure here silently leaves it on, which would make a
         * deliberate `disabled` configuration look like it took effect when it did not. */
        ESP_LOGW(TAG, "mmwlan_set_ampdu_enabled(%d) returned %d — aggregation is UNCHANGED "
                      "(it defaults to enabled), so this node is not in the requested state",
                 (int)want_ampdu, (int)ampdu);
    }

    /*
     * Leaf mode. Runtime-settable before or after mmwlan_mesh_start(); setting it first
     * means the node never relays anything, not even during bring-up.
     */
#if CONFIG_EXAMPLE_MESH_LEAF
    mmwlan_mesh_set_multihop(false);
    ESP_LOGI(TAG, "leaf mode: this node peers but will not forward for others");
#endif

    struct mmwlan_mesh_args args = { 0 };
    memcpy(args.if_addr, g_mesh_mac, sizeof(g_mesh_mac));
    /* Mesh ID and channel: saved on the settings page, else the values built into the image. */
    const char *mesh_id = node_cfg()->mesh_id;
    const unsigned mesh_chan = node_cfg()->chan;
    memcpy(args.mesh_id, mesh_id, strlen(mesh_id));
    args.mesh_id_len = strlen(mesh_id);
    args.s1g_chan_num = (uint8_t)mesh_chan;
    args.beacon_interval_tu = 100;
    args.max_plinks = MESH_MAX_PLINKS;

    ESP_LOGI(TAG, "starting mesh (id=\"%s\" chan=%u mac=" MACSTR ")",
             mesh_id, mesh_chan, MAC2STR(g_mesh_mac));

    enum mmwlan_status status = mmwlan_mesh_start(&args);
    if (status != MMWLAN_SUCCESS)
    {
        if (!node_cfg_mesh_is_builtin())
        {
            /* Most likely a channel number this country does not have. Go back to the built-in
             * mesh ID and channel so the board is not left off the air. Other settings stay. */
            ESP_LOGE(TAG, "the radio refused the saved mesh settings (channel %u, status=%d). Forgetting the saved"
                          " mesh ID and channel: %s. Restarting.", mesh_chan, (int)status,
                     node_cfg_drop_mesh() ? "done" : "FAILED");
            vTaskDelay(pdMS_TO_TICKS(2000));
            node_restart("saved-channel-refused");
        }
        ESP_LOGE(TAG, "mmwlan_mesh_start failed, status=%d. Restarting in 10 s.", (int)status);
        vTaskDelay(pdMS_TO_TICKS(10000));
        node_restart("mesh-start-failed");
    }
    ESP_LOGI(TAG, "mesh interface up, beaconing on channel %u", mesh_chan);
    ESP_LOGI(TAG, "firmware advertises A-MPDU: %d", mmwlan_ampdu_capability_advertised());

    extern void rns_task_start(void); rns_task_start();
    xTaskCreate(mesh_net_task, "mesh_net", 4096, NULL, 5, NULL);

    /* Heartbeat: which peers this node has established a mesh peer link with. */
    uint32_t uptime_s = 0;
    for (;;)
    {
        vTaskDelay(pdMS_TO_TICKS(1000));
        uptime_s++;
        if (uptime_s % HEARTBEAT_S != 0)
        {
            continue;
        }

        /* Every station this node holds a peer entry for, established or not, with the signal
         * level of its last beacon as the radio chip reported it. */
        static struct mmwlan_mesh_peer_signal sig[UMAC_MESH_MAX_PEERS];
        uint8_t n_sig = mmwlan_mesh_peer_signals(sig, UMAC_MESH_MAX_PEERS);
        uint8_t n_peers = mmwlan_mesh_peer_count(NULL);

        /* Every status line goes into the log on the settings page. The USB console gets one
         * set a minute. */
        const bool serial = (uptime_s % NODE_SERIAL_STATUS_S) == 0;
        const uint32_t ts = esp_log_timestamp();

        node_status(serial, "I (%" PRIu32 ") mesh: uptime=%" PRIu32 "s established_peers=%u gates_known=%u heap=%" PRIu32
                      " boots=%" PRIu32 " last_restart=%s%s%s mode=%s\n",
                 ts, uptime_s, (unsigned)n_peers, (unsigned)mmwlan_mesh_gate_count(),
                 esp_get_free_heap_size(), boots, reset_reason_name(reset_reason),
                 g_restart_note[0] ? "/" : "", g_restart_note,
                 node_setup_session() ? "setup" : (node_cfg()->companion ? "companion" : "standalone"));

        static const char *const link_names[] = { "listen", "open-sent", "open-received",
                                                  "confirm-received", "established", "holding" };
        for (uint8_t i = 0; i < n_sig; i++)
        {
            const char *st = sig[i].link_state < 6 ? link_names[sig[i].link_state] : "?";
            if (sig[i].has_signal)
            {
                node_status(serial, "I (%" PRIu32 ") mesh:   peer[%u] " MACSTR " link=%s rssi=%d dBm noise=%d dBm snr=%d dB beacon_age=%" PRIu32 " ms\n",
                         ts, i, MAC2STR(sig[i].mac), st, (int)sig[i].rssi_dbm, (int)sig[i].noise_dbm,
                         (int)sig[i].rssi_dbm - (int)sig[i].noise_dbm, sig[i].age_ms);
            }
            else
            {
                node_status(serial, "I (%" PRIu32 ") mesh:   peer[%u] " MACSTR " link=%s rssi=none-yet\n", ts, i, MAC2STR(sig[i].mac), st);
            }
        }
    }
}
