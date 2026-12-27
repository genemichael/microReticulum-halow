/*
 * Settings kept in flash (NVS namespace "cfg"), and the setup button.
 *
 * Saved values win. The values compiled into the image are only what a board uses until
 * something is saved, and what it goes back to when the settings are erased. Saved settings
 * that do not pass the checks are ignored, so a bad save cannot leave a board unreachable.
 * The Reticulum identities live in another namespace ("rns") and are never touched here.
 *
 * Button (GPIO0 on the RC32-68). Everything happens on RELEASE: GPIO0 is the pin the chip
 * reads at reset to choose flashing mode, so the board must never restart while it is held.
 *   held 5 s, then released: Bluetooth pairing mode for a short while (images with Bluetooth).
 *   held 10 s, then released: restart into a setup session. The access point and settings
 *     page come up for that one start with the saved name and password, even in standalone
 *     mode. Saved settings are not changed.
 *   held 20 s, then released: erase the saved settings, then a setup session.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_system.h"
#include "nvs.h"
#include "sdkconfig.h"

#include "node.h"

static const char *TAG = "node-cfg";

#define CFG_NS "cfg"
#define SETUP_MAGIC 0x53455455u /* 'SETU' */
#define HOLD_PAIR_MS 5000
#define HOLD_SETUP_MS 10000
#define HOLD_ERASE_MS 20000

/* Survives a software restart, not a power cycle. */
static RTC_NOINIT_ATTR uint32_t s_setup_flag;

static node_cfg_t s_cfg;
static bool s_setup;

static bool printable(const char *s)
{
    for (; *s; s++)
    {
        if (*s < 0x20 || *s > 0x7e)
        {
            return false;
        }
    }
    return true;
}

void node_cfg_defaults(node_cfg_t *c)
{
    memset(c, 0, sizeof(*c));
#ifdef CONFIG_RNS_AP
    c->companion = true;
#endif
    if (strlen(CONFIG_RNS_AP_SSID) > 0)
    {
        strlcpy(c->ssid, CONFIG_RNS_AP_SSID, sizeof(c->ssid));
    }
    else
    {
        /* A different name on every board from one image: the last two bytes of its MAC. */
        uint8_t mac[6] = { 0 };
        (void)esp_efuse_mac_get_default(mac);
        snprintf(c->ssid, sizeof(c->ssid), "RNS-HaLow-%02X%02X", mac[4], mac[5]);
    }
    strlcpy(c->ap_pass, CONFIG_RNS_AP_PASSWORD, sizeof(c->ap_pass));
    strlcpy(c->portal_pass, CONFIG_RNS_PORTAL_PASSWORD, sizeof(c->portal_pass));
    strlcpy(c->mesh_id, CONFIG_EXAMPLE_MESH_ID, sizeof(c->mesh_id));
    c->chan = (uint16_t)CONFIG_EXAMPLE_MESH_S1G_CHANNEL;
}

bool node_cfg_valid(const node_cfg_t *c, const char **why)
{
    const char *w = NULL;
    size_t n = strlen(c->ssid), p = strlen(c->ap_pass), q = strlen(c->portal_pass), m = strlen(c->mesh_id);
    if (n < 1 || n > 32 || !printable(c->ssid))
    {
        w = "The access point name must be 1 to 32 plain characters.";
    }
    else if ((p != 0 && (p < 8 || p > 63)) || !printable(c->ap_pass))
    {
        w = "The access point password must be 8 to 63 plain characters, or empty for an open network.";
    }
    else if (q < 1 || q > 32 || !printable(c->portal_pass))
    {
        w = "The settings page password must be 1 to 32 plain characters.";
    }
    else if (m < 1 || m > 32 || !printable(c->mesh_id))
    {
        w = "The mesh ID must be 1 to 32 plain characters.";
    }
    else if (c->chan < 1 || c->chan > 255)
    {
        w = "The HaLow channel must be a number from 1 to 255.";
    }
    if (why)
    {
        *why = w;
    }
    return w == NULL;
}

static void load(void)
{
    node_cfg_t d;
    node_cfg_defaults(&d);
    s_cfg = d;

    nvs_handle_t h;
    if (nvs_open(CFG_NS, NVS_READONLY, &h) != ESP_OK)
    {
        ESP_LOGI(TAG, "no saved settings, using the values built into the image");
        return;
    }
    node_cfg_t c = d;
    uint8_t mode = 0;
    size_t len;
    bool any = false;
    if (nvs_get_u8(h, "mode", &mode) == ESP_OK)
    {
        c.companion = (mode != 0);
        any = true;
    }
    len = sizeof(c.ssid);
    if (nvs_get_str(h, "ssid", c.ssid, &len) == ESP_OK)
    {
        any = true;
    }
    len = sizeof(c.ap_pass);
    if (nvs_get_str(h, "appass", c.ap_pass, &len) == ESP_OK)
    {
        any = true;
    }
    len = sizeof(c.portal_pass);
    if (nvs_get_str(h, "ppass", c.portal_pass, &len) == ESP_OK)
    {
        any = true;
    }
    len = sizeof(c.mesh_id);
    if (nvs_get_str(h, "meshid", c.mesh_id, &len) == ESP_OK)
    {
        any = true;
    }
    if (nvs_get_u16(h, "chan", &c.chan) == ESP_OK)
    {
        any = true;
    }
    nvs_close(h);

    const char *why = NULL;
    if (!any)
    {
        ESP_LOGI(TAG, "no saved settings, using the values built into the image");
    }
    else if (!node_cfg_valid(&c, &why))
    {
        ESP_LOGW(TAG, "saved settings ignored (%s), using the values built into the image", why);
    }
    else
    {
        s_cfg = c;
        ESP_LOGI(TAG, "saved settings loaded");
    }
}

void node_cfg_init(void)
{
    /* Honour the flag only after a restart this firmware asked for; after power-on the
     * memory it lives in holds noise. */
    s_setup = (esp_reset_reason() == ESP_RST_SW && s_setup_flag == SETUP_MAGIC);
    s_setup_flag = 0;
    load();
    ESP_LOGW(TAG, "firmware version " NODE_FW_VERSION);
    ESP_LOGW(TAG, "mode: %s%s, access point name \"%s\"", s_cfg.companion ? "companion" : "standalone",
             s_setup ? " (setup session for this start)" : "", s_cfg.ssid);
    ESP_LOGW(TAG, "HaLow mesh ID and channel: %s", node_cfg_mesh_is_builtin() ? "the ones built into the image" : "saved on this board");
}

const node_cfg_t *node_cfg(void) { return &s_cfg; }
bool node_setup_session(void) { return s_setup; }
#ifdef CONFIG_RNS_BLE_RNODE
/* An image with Bluetooth keeps the 2.4 GHz radio off: the two together ran the board out of
 * internal memory (seen 2026-12-02). The access point and settings page still come up for a
 * setup session (button held 10 s), and Bluetooth stays off for that start. */
bool node_ap_active(void) { return s_setup; }
#else
bool node_ap_active(void) { return s_cfg.companion || s_setup; }
#endif
bool node_using_default_ap_pass(void) { return strcmp(s_cfg.ap_pass, CONFIG_RNS_AP_PASSWORD) == 0; }
bool node_using_default_portal_pass(void) { return strcmp(s_cfg.portal_pass, CONFIG_RNS_PORTAL_PASSWORD) == 0; }

bool node_cfg_save(const node_cfg_t *c)
{
    if (!node_cfg_valid(c, NULL))
    {
        return false;
    }
    nvs_handle_t h;
    if (nvs_open(CFG_NS, NVS_READWRITE, &h) != ESP_OK)
    {
        return false;
    }
    bool ok = nvs_set_u8(h, "mode", c->companion ? 1 : 0) == ESP_OK
              && nvs_set_str(h, "ssid", c->ssid) == ESP_OK
              && nvs_set_str(h, "appass", c->ap_pass) == ESP_OK
              && nvs_set_str(h, "ppass", c->portal_pass) == ESP_OK
              && nvs_set_str(h, "meshid", c->mesh_id) == ESP_OK
              && nvs_set_u16(h, "chan", c->chan) == ESP_OK
              && nvs_commit(h) == ESP_OK;
    nvs_close(h);
    return ok;
}

bool node_cfg_mesh_is_builtin(void)
{
    return strcmp(s_cfg.mesh_id, CONFIG_EXAMPLE_MESH_ID) == 0 && s_cfg.chan == (uint16_t)CONFIG_EXAMPLE_MESH_S1G_CHANNEL;
}

/* Used when the radio refuses the saved channel, so a wrong number cannot leave a board off the air. */
bool node_cfg_drop_mesh(void)
{
    nvs_handle_t h;
    if (nvs_open(CFG_NS, NVS_READWRITE, &h) != ESP_OK)
    {
        return false;
    }
    esp_err_t a = nvs_erase_key(h, "meshid"), b = nvs_erase_key(h, "chan");
    bool ok = (a == ESP_OK || a == ESP_ERR_NVS_NOT_FOUND) && (b == ESP_OK || b == ESP_ERR_NVS_NOT_FOUND)
              && nvs_commit(h) == ESP_OK;
    nvs_close(h);
    return ok;
}

bool node_cfg_erase(void)
{
    nvs_handle_t h;
    if (nvs_open(CFG_NS, NVS_READWRITE, &h) != ESP_OK)
    {
        return false;
    }
    bool ok = nvs_erase_all(h) == ESP_OK && nvs_commit(h) == ESP_OK;
    nvs_close(h);
    return ok;
}

#if CONFIG_RNS_BUTTON_GPIO >= 0
static void button_task(void *arg)
{
    (void)arg;
    const gpio_num_t pin = (gpio_num_t)CONFIG_RNS_BUTTON_GPIO;
    uint32_t held_ms = 0;
    bool said_pair = false, said_setup = false, said_erase = false;
    for (;;)
    {
        vTaskDelay(pdMS_TO_TICKS(50));
        if (gpio_get_level(pin) == 0)
        {
            held_ms += 50;
            if (held_ms >= HOLD_PAIR_MS && !said_pair)
            {
                said_pair = true;
                ESP_LOGW(TAG, "button held 5 s: release now for Bluetooth pairing mode, or keep holding to 10 s for a setup session");
            }
            if (held_ms >= HOLD_SETUP_MS && !said_setup)
            {
                said_setup = true;
                ESP_LOGW(TAG, "button held 10 s: release now for a setup session, or keep holding to 20 s to erase saved settings");
            }
            if (held_ms >= HOLD_ERASE_MS && !said_erase)
            {
                said_erase = true;
                ESP_LOGW(TAG, "button held 20 s: release now to erase saved settings");
            }
            continue;
        }
        /* Released. */
        if (held_ms >= HOLD_ERASE_MS)
        {
            ESP_LOGW(TAG, "erasing saved settings: %s", node_cfg_erase() ? "done" : "FAILED");
            s_setup_flag = SETUP_MAGIC;
            node_restart("settings-erased");
        }
        else if (held_ms >= HOLD_SETUP_MS)
        {
            s_setup_flag = SETUP_MAGIC;
            node_restart("setup-session");
        }
        else if (held_ms >= HOLD_PAIR_MS)
        {
            node_ble_pairing_open();
        }
        held_ms = 0;
        said_pair = said_setup = said_erase = false;
    }
}

void node_button_start(void)
{
    const gpio_num_t pin = (gpio_num_t)CONFIG_RNS_BUTTON_GPIO;
    gpio_reset_pin(pin);
    gpio_set_direction(pin, GPIO_MODE_INPUT);
    gpio_set_pull_mode(pin, GPIO_PULLUP_ONLY);
    xTaskCreate(button_task, "button", 3072, NULL, 3, NULL);
    ESP_LOGI(TAG, "setup button on GPIO%d: hold 5 s and release for Bluetooth pairing, 10 s for a setup session, 20 s to erase saved settings",
             CONFIG_RNS_BUTTON_GPIO);
}
#else
void node_button_start(void) {}
#endif
