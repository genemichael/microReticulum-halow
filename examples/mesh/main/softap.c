/*
 * 2.4 GHz access point on the ESP32-S3's own WiFi radio, beside the HaLow mesh.
 * Phones join it and reach the Reticulum TCP server on this board (TcpServerInterface).
 * Nothing is routed between the two radios at the IP level: Reticulum does the carrying.
 *
 * Pattern from the HaLow component's dual_if example. Errors are logged, not fatal, so a
 * failure here leaves the HaLow side running.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "sdkconfig.h"

#include <string.h>
#include "esp_event.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_wifi.h"

#include "node.h"

static const char *TAG = "rns-ap";

static void ap_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    if (base != WIFI_EVENT) return;
    if (id == WIFI_EVENT_AP_START) {
        ESP_LOGI(TAG, "2.4 GHz access point \"%s\" started, channel %d", node_cfg()->ssid, CONFIG_RNS_AP_CHANNEL);
    } else if (id == WIFI_EVENT_AP_STACONNECTED) {
        wifi_event_ap_staconnected_t *e = (wifi_event_ap_staconnected_t *)data;
        ESP_LOGI(TAG, "client joined " MACSTR, MAC2STR(e->mac));
    } else if (id == WIFI_EVENT_AP_STADISCONNECTED) {
        wifi_event_ap_stadisconnected_t *e = (wifi_event_ap_stadisconnected_t *)data;
        ESP_LOGI(TAG, "client left " MACSTR, MAC2STR(e->mac));
    }
}

#define AP_TRY(call) do { esp_err_t e_ = (call); if (e_ != ESP_OK) { \
    ESP_LOGE(TAG, "%s failed: %s. No 2.4 GHz access point.", #call, esp_err_to_name(e_)); return; } } while (0)

/* Call after esp_netif_init(), esp_event_loop_create_default() and node_cfg_init().
 * Does nothing in standalone mode unless this start is a setup session. */
void rns_ap_start(void)
{
    if (!node_ap_active())
    {
        ESP_LOGW(TAG, "standalone mode: 2.4 GHz radio off");
        return;
    }
    const node_cfg_t *c = node_cfg();
    const char *why = NULL;
    if (!node_cfg_valid(c, &why))
    {
        ESP_LOGE(TAG, "%s No 2.4 GHz access point.", why);
        return;
    }
    size_t pass_len = strlen(c->ap_pass);

    /* Default AP netif: 192.168.4.1/24 with a DHCP server for the clients. */
    esp_netif_t *ap = esp_netif_create_default_wifi_ap();
    if (ap == NULL) {
        ESP_LOGE(TAG, "could not create the access point network interface");
        return;
    }
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    AP_TRY(esp_wifi_init(&cfg));
    AP_TRY(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    AP_TRY(esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &ap_event, NULL, NULL));

    wifi_config_t wc = { 0 };
    memcpy(wc.ap.ssid, c->ssid, strlen(c->ssid));
    wc.ap.ssid_len = strlen(c->ssid);
    if (pass_len > 0) {
        memcpy(wc.ap.password, c->ap_pass, pass_len);
        wc.ap.authmode = WIFI_AUTH_WPA2_PSK;
    } else {
        wc.ap.authmode = WIFI_AUTH_OPEN;
    }
    wc.ap.channel = CONFIG_RNS_AP_CHANNEL;
    wc.ap.max_connection = CONFIG_RNS_AP_MAX_CLIENTS;
    wc.ap.pmf_cfg.required = false;

    AP_TRY(esp_wifi_set_mode(WIFI_MODE_AP));
    AP_TRY(esp_wifi_set_config(WIFI_IF_AP, &wc));
    AP_TRY(esp_wifi_start());
    ESP_LOGI(TAG, "access point configured: name \"%s\", %s, up to %d clients",
             c->ssid, pass_len ? "WPA2" : "OPEN", CONFIG_RNS_AP_MAX_CLIENTS);
}
