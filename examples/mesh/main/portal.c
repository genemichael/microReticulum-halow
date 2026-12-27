/*
 * Settings page on the 2.4 GHz access point, http://192.168.4.1/
 *
 * - Login: user "admin" and the settings page password (HTTP basic authentication).
 * - Reachable from the access point only. A connection that arrives on any other address
 *   of this board (the HaLow side) is closed before a byte is read.
 * - No captive portal. The board does not answer name lookups or redirect other addresses,
 *   so a phone that joins is not asked to "sign in to the network". The user opens the page
 *   by typing the address.
 * - Saving restarts the board. The identities are kept, so its Reticulum addresses do not change.
 *
 * Behaviour follows the config portal of the rns_gateway firmware; the code is new, on
 * ESP-IDF's own web server.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "lwip/sockets.h"
#include "mbedtls/base64.h"
#include "sdkconfig.h"

#include "node.h"

static const char *TAG = "portal";

#define AP_IFKEY "WIFI_AP_DEF"
#define BODY_MAX 832

static uint32_t ap_addr(void) /* network byte order, 0 if the access point is not up */
{
    esp_netif_t *ap = esp_netif_get_handle_from_ifkey(AP_IFKEY);
    esp_netif_ip_info_t ip;
    if (ap == NULL || esp_netif_get_ip_info(ap, &ip) != ESP_OK)
    {
        return 0;
    }
    return ip.ip.addr;
}

/* ---- only the access point may reach the page ---- */

static esp_err_t only_from_ap(httpd_handle_t hd, int fd)
{
    (void)hd;
    struct sockaddr_storage ss;
    socklen_t len = sizeof(ss);
    uint32_t local = 0, want = ap_addr();
    if (getsockname(fd, (struct sockaddr *)&ss, &len) == 0)
    {
        if (ss.ss_family == AF_INET)
        {
            local = ((struct sockaddr_in *)&ss)->sin_addr.s_addr;
        }
#if CONFIG_LWIP_IPV6
        else if (ss.ss_family == AF_INET6)
        {
            /* An IPv4 client on a dual-stack listener shows as ::ffff:a.b.c.d */
            const struct sockaddr_in6 *a6 = (const struct sockaddr_in6 *)&ss;
            const uint8_t *b = (const uint8_t *)&a6->sin6_addr;
            static const uint8_t mapped[12] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff };
            if (memcmp(b, mapped, 12) == 0)
            {
                memcpy(&local, b + 12, 4);
            }
        }
#endif
    }
    if (want == 0 || local != want)
    {
        return ESP_FAIL; /* the server closes the connection */
    }
    return ESP_OK;
}

/* ---- login ---- */

static bool denied(httpd_req_t *req)
{
    char want[160], plain[80], got[200];
    size_t n = 0;
    snprintf(plain, sizeof(plain), "%s:%s", NODE_PORTAL_USER, node_cfg()->portal_pass);
    strcpy(want, "Basic ");
    if (mbedtls_base64_encode((unsigned char *)want + 6, sizeof(want) - 7, &n, (const unsigned char *)plain,
                              strlen(plain)) == 0)
    {
        want[6 + n] = 0;
        if (httpd_req_get_hdr_value_str(req, "Authorization", got, sizeof(got)) == ESP_OK && strcmp(got, want) == 0)
        {
            return false;
        }
    }
    httpd_resp_set_status(req, "401 Unauthorized");
    httpd_resp_set_hdr(req, "WWW-Authenticate", "Basic realm=\"RNS HaLow node\"");
    httpd_resp_set_type(req, "text/plain");
    httpd_resp_sendstr(req, "Login needed. User: admin");
    return true;
}

/* ---- small helpers ---- */

static void send_esc(httpd_req_t *req, const char *s)
{
    char out[256];
    size_t o = 0;
    for (; *s; s++)
    {
        const char *rep = NULL;
        switch (*s)
        {
        case '&': rep = "&amp;"; break;
        case '<': rep = "&lt;"; break;
        case '>': rep = "&gt;"; break;
        case '"': rep = "&quot;"; break;
        case '\'': rep = "&#39;"; break;
        default: break;
        }
        if (o + 8 >= sizeof(out))
        {
            out[o] = 0;
            httpd_resp_sendstr_chunk(req, out);
            o = 0;
        }
        if (rep)
        {
            size_t n = strlen(rep);
            memcpy(out + o, rep, n);
            o += n;
        }
        else
        {
            out[o++] = *s;
        }
    }
    if (o > 0)
    {
        out[o] = 0;
        httpd_resp_sendstr_chunk(req, out);
    }
}

static int hexval(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    c = (char)tolower((unsigned char)c);
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

/* Value of one field of a posted form, decoded. False if the field is absent or too long. */
static bool form_field(const char *body, const char *name, char *out, size_t max)
{
    size_t nl = strlen(name);
    const char *p = body;
    while (p && *p)
    {
        const char *amp = strchr(p, '&');
        size_t seg = amp ? (size_t)(amp - p) : strlen(p);
        if (seg > nl && strncmp(p, name, nl) == 0 && p[nl] == '=')
        {
            const char *v = p + nl + 1, *ve = p + seg;
            size_t o = 0;
            while (v < ve)
            {
                char c = *v++;
                if (c == '+')
                {
                    c = ' ';
                }
                else if (c == '%' && ve - v >= 2 && hexval(v[0]) >= 0 && hexval(v[1]) >= 0)
                {
                    c = (char)(hexval(v[0]) * 16 + hexval(v[1]));
                    v += 2;
                }
                if (o + 1 >= max)
                {
                    return false;
                }
                out[o++] = c;
            }
            out[o] = 0;
            return true;
        }
        p = amp ? amp + 1 : NULL;
    }
    return false;
}

static bool read_body(httpd_req_t *req, char *buf, size_t max)
{
    if (req->content_len == 0 || req->content_len >= max)
    {
        return false;
    }
    size_t got = 0;
    while (got < req->content_len)
    {
        int r = httpd_req_recv(req, buf + got, req->content_len - got);
        if (r <= 0)
        {
            return false;
        }
        got += (size_t)r;
    }
    buf[got] = 0;
    return true;
}

static void restart_task(void *arg)
{
    vTaskDelay(pdMS_TO_TICKS(1500)); /* let the answer reach the browser */
    node_restart((const char *)arg);
}

static void restart_soon(const char *why)
{
    xTaskCreate(restart_task, "restart", 3072, (void *)why, 3, NULL);
}

#define PAGE_HEAD \
    "<!doctype html><html><head><meta charset='utf-8'>" \
    "<meta name='viewport' content='width=device-width,initial-scale=1'>" \
    "<title>RNS HaLow node</title><style>" \
    "body{font:15px/1.45 system-ui,sans-serif;margin:0;padding:1rem;max-width:34rem;background:#111;color:#eee}" \
    "h1{font-size:1.2rem;margin:.2rem 0 1rem}" \
    "h2{font-size:.95rem;margin:1.4rem 0 .4rem;color:#8bd;border-bottom:1px solid #333;padding-bottom:.2rem}" \
    "label{display:block;margin:.5rem 0 .1rem;font-size:.85rem;color:#bbb}" \
    "input[type=text],input[type=password],select{width:100%;box-sizing:border-box;padding:.45rem;" \
    "background:#1c1c1c;color:#eee;border:1px solid #444;border-radius:4px}" \
    "button{margin-top:1.2rem;padding:.6rem 1rem;border:0;border-radius:4px;background:#2a7;color:#000;" \
    "font-weight:600}button.warn{background:#a33;color:#fff}" \
    "pre{background:#000;border:1px solid #333;padding:.6rem;overflow-x:auto;font-size:.8rem;border-radius:4px;" \
    "white-space:pre-wrap;word-break:break-all}" \
    ".note{color:#999;font-size:.8rem;margin:.3rem 0}.alert{background:#532;border:1px solid #a63;" \
    "padding:.6rem;border-radius:4px;margin:.6rem 0}a{color:#8bd}" \
    "a.btn{display:inline-block;margin:.2rem .4rem .2rem 0;padding:.5rem .8rem;border:1px solid #8bd;" \
    "border-radius:4px;color:#8bd;text-decoration:none;font-weight:600}" \
    "</style></head><body><h1>RNS HaLow node</h1>"

static esp_err_t message_page(httpd_req_t *req, const char *text, bool back)
{
    httpd_resp_set_type(req, "text/html");
    httpd_resp_sendstr_chunk(req, PAGE_HEAD "<p>");
    send_esc(req, text);
    httpd_resp_sendstr_chunk(req, back ? "</p><p><a href='/'>Back</a></p></body></html>" : "</p></body></html>");
    return httpd_resp_sendstr_chunk(req, NULL);
}

/* ---- pages ---- */

static esp_err_t root_get(httpd_req_t *req)
{
    if (denied(req))
    {
        return ESP_OK;
    }
    const node_cfg_t *c = node_cfg();
    char line[400];

    httpd_resp_set_type(req, "text/html");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_sendstr_chunk(req, PAGE_HEAD);

    if (node_setup_session())
    {
        httpd_resp_sendstr_chunk(req, "<div class='alert'>Setup session. The access point is on for this start only"
                                      " because the button was held. Saved settings are unchanged until you save.</div>");
    }
    if (node_using_default_ap_pass() || node_using_default_portal_pass())
    {
        httpd_resp_sendstr_chunk(req, "<div class='alert'>This board still uses a password that is printed in the"
                                      " public documentation. Anyone in WiFi range can join it and change these"
                                      " settings. Change both passwords below.</div>");
    }

    httpd_resp_sendstr_chunk(req, "<h2>Connect a Reticulum app</h2><p class='note'>Join this WiFi, then add a TCP"
                                  " client interface in Sideband, Columba or NomadNet:</p><pre>");
    snprintf(line, sizeof(line), "host 192.168.4.1\nport %d", CONFIG_RNS_TCP_SERVER_PORT);
    httpd_resp_sendstr_chunk(req, line);
    httpd_resp_sendstr_chunk(req, "</pre><h2>Status</h2><pre>");
    if (node_log_last("uptime=", line, sizeof(line)))
    {
        send_esc(req, line);
        httpd_resp_sendstr_chunk(req, "\n");
    }
    if (node_log_last("RNS: status", line, sizeof(line)))
    {
        send_esc(req, line);
    }
    httpd_resp_sendstr_chunk(req, "</pre><p><a class='btn' href='/log'>View the log</a> <a class='btn' href='/events'>Connections and restarts</a>"
                                  " <a class='btn' href='/log.txt'>Download the log</a></p>"
                                  "<h2>Report a problem</h2><p class='note'>Firmware version " NODE_FW_VERSION ". Open an issue at"
                                  " github.com/genemichael/microReticulum-halow/issues for every problem. This step is"
                                  " required. Say which version this is and what you saw.</p>"
                                  "<p class='note'>The log shows this board's MAC address, network addresses and Reticulum"
                                  " hashes. If you would rather not post it in public, email it to hello@thisagaingm.com"
                                  " and put the issue number in the subject.</p>");

    httpd_resp_sendstr_chunk(req, "<form method='POST' action='/save'><h2>Mode</h2>"
                                  "<label for='mode'>This board runs as</label><select id='mode' name='mode'>");
    httpd_resp_sendstr_chunk(req, c->companion ? "<option value='1' selected>" : "<option value='1'>");
    httpd_resp_sendstr_chunk(req, "Companion: 2.4 GHz access point on, phones connect here</option>");
    httpd_resp_sendstr_chunk(req, c->companion ? "<option value='0'>" : "<option value='0' selected>");
    httpd_resp_sendstr_chunk(req, "Standalone: 2.4 GHz off, HaLow relay only</option></select>"
                                  "<p class='note'>In standalone mode this page is not reachable. To get back, hold the"
                                  " button for 10 seconds and release it. Holding 20 seconds erases the saved settings.</p>"
                                  "<h2>Access point</h2><label for='ssid'>Name</label>"
                                  "<input type='text' id='ssid' name='ssid' maxlength='32' value='");
    send_esc(req, c->ssid);
    httpd_resp_sendstr_chunk(req, "'><label for='appass'>Password (8 to 63 characters, empty for an open network)</label>"
                                  "<input type='text' id='appass' name='appass' maxlength='63' autocomplete='off' value='");
    send_esc(req, c->ap_pass);
    httpd_resp_sendstr_chunk(req, "'><h2>HaLow mesh</h2><label for='meshid'>Mesh ID</label>"
                                  "<input type='text' id='meshid' name='meshid' maxlength='32' autocomplete='off' value='");
    send_esc(req, c->mesh_id);
    snprintf(line, sizeof(line), "'><label for='chan'>Channel number</label>"
                                 "<input type='text' id='chan' name='chan' maxlength='3' inputmode='numeric' value='%u'>",
             (unsigned)c->chan);
    httpd_resp_sendstr_chunk(req, line);
    httpd_resp_sendstr_chunk(req, "<p class='note'>Every HaLow device on your network must use the same mesh ID and"
                                  " channel. A board with different values cannot hear the others. The channel number"
                                  " also sets the channel width, and must be one your country allows. If the radio"
                                  " refuses the number, the board goes back to its built-in mesh ID and channel.</p>"
                                  "<h2>Settings page</h2><label for='ppass'>New password for this page"
                                  " (leave empty to keep the current one)</label>"
                                  "<input type='password' id='ppass' name='ppass' maxlength='32' autocomplete='new-password'>"
                                  "<p class='note'>The login user is always admin.</p>"
                                  "<button type='submit'>Save and restart</button></form>"
                                  "<h2>Other</h2><form method='POST' action='/reboot'>"
                                  "<button type='submit'>Restart</button></form>"
                                  "<form method='POST' action='/reset' onsubmit=\"return confirm('Erase the saved"
                                  " settings and go back to the built-in ones?')\">"
                                  "<button type='submit' class='warn'>Erase saved settings</button></form>"
                                  "<p class='note'>Erasing settings does not change this node's Reticulum identity.</p>"
                                  "</body></html>");
    return httpd_resp_sendstr_chunk(req, NULL);
}

static esp_err_t save_post(httpd_req_t *req)
{
    if (denied(req))
    {
        return ESP_OK;
    }
    char body[BODY_MAX], mode[4], ppass[40], chan[8];
    node_cfg_t c = *node_cfg();
    if (!read_body(req, body, sizeof(body)) || !form_field(body, "mode", mode, sizeof(mode))
        || !form_field(body, "ssid", c.ssid, sizeof(c.ssid)) || !form_field(body, "appass", c.ap_pass, sizeof(c.ap_pass))
        || !form_field(body, "meshid", c.mesh_id, sizeof(c.mesh_id)) || !form_field(body, "chan", chan, sizeof(chan)))
    {
        return message_page(req, "Not saved: the form was incomplete or a value was too long.", true);
    }
    {
        char *end = NULL;
        long v = strtol(chan, &end, 10);
        if (chan[0] == 0 || *end != 0 || v < 1 || v > 255)
        {
            return message_page(req, "Not saved: the HaLow channel must be a number from 1 to 255.", true);
        }
        c.chan = (uint16_t)v;
    }
    c.companion = (mode[0] == '1');
    if (form_field(body, "ppass", ppass, sizeof(ppass)) && ppass[0] != 0)
    {
        if (strlen(ppass) > 32)
        {
            return message_page(req, "Not saved: the settings page password must be 1 to 32 plain characters.", true);
        }
        strlcpy(c.portal_pass, ppass, sizeof(c.portal_pass));
    }
    const char *why = NULL;
    if (!node_cfg_valid(&c, &why))
    {
        char msg[160];
        snprintf(msg, sizeof(msg), "Not saved: %s", why);
        return message_page(req, msg, true);
    }
    if (!node_cfg_save(&c))
    {
        return message_page(req, "Not saved: writing to flash failed.", true);
    }
    ESP_LOGW(TAG, "settings saved from the page: mode %s, access point name \"%s\", HaLow channel %u", c.companion ? "companion" : "standalone",
             c.ssid, (unsigned)c.chan);
    restart_soon("settings-saved");
    return message_page(req,
                        c.companion ? "Saved. The board is restarting. Join its WiFi again, using the new name and"
                                      " password if you changed them."
                                    : "Saved. The board is restarting in standalone mode with 2.4 GHz off. To reach this"
                                      " page again, hold the button for 10 seconds and release it.",
                        false);
}

static esp_err_t reset_post(httpd_req_t *req)
{
    if (denied(req))
    {
        return ESP_OK;
    }
    if (!node_cfg_erase())
    {
        return message_page(req, "Nothing erased: writing to flash failed.", true);
    }
    ESP_LOGW(TAG, "saved settings erased from the page");
    restart_soon("settings-erased");
    return message_page(req, "Saved settings erased. The board is restarting with its built-in name and passwords.", false);
}

static esp_err_t reboot_post(httpd_req_t *req)
{
    if (denied(req))
    {
        return ESP_OK;
    }
    restart_soon("restart-from-page");
    return message_page(req, "Restarting.", false);
}

static esp_err_t send_text_as(httpd_req_t *req, bool events, bool download)
{
    size_t max = events ? node_events_size() : node_log_size();
    char *buf = malloc(max ? max : 1);
    if (buf == NULL)
    {
        httpd_resp_send_500(req);
        return ESP_OK;
    }
    size_t n = events ? node_events_copy(buf, max) : node_log_copy(buf, max);
    httpd_resp_set_type(req, "text/plain; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    if (download)
    {
        httpd_resp_set_hdr(req, "Content-Disposition", "attachment; filename=\"rns-halow-log.txt\"");
    }
    esp_err_t e = httpd_resp_send(req, buf, (ssize_t)n);
    free(buf);
    return e;
}

static esp_err_t send_text(httpd_req_t *req, bool events) { return send_text_as(req, events, false); }

/* The same log as a file to save and send with a problem report. */
static esp_err_t log_file_get(httpd_req_t *req)
{
    if (denied(req))
    {
        return ESP_OK;
    }
    return send_text_as(req, false, true);
}

static esp_err_t log_get(httpd_req_t *req)
{
    if (denied(req))
    {
        return ESP_OK;
    }
    return send_text(req, false);
}

/* Starts, restarts, phones joining and leaving, settings changes: kept apart from the log so
 * the status lines cannot push them out. */
static esp_err_t events_get(httpd_req_t *req)
{
    if (denied(req))
    {
        return ESP_OK;
    }
    return send_text(req, true);
}

void node_portal_start(void)
{
    if (!node_ap_active())
    {
        return;
    }
    /* The access point gets its address a moment after it is started. */
    for (int i = 0; i < 50 && ap_addr() == 0; i++)
    {
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    if (ap_addr() == 0)
    {
        ESP_LOGE(TAG, "the access point is not up: no settings page");
        return;
    }
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.server_port = 80;
    cfg.max_open_sockets = 4;
    cfg.max_uri_handlers = 8;
    cfg.stack_size = 8192;
    cfg.lru_purge_enable = true;
    cfg.open_fn = only_from_ap;
    httpd_handle_t srv = NULL;
    esp_err_t e = httpd_start(&srv, &cfg);
    if (e != ESP_OK)
    {
        ESP_LOGE(TAG, "settings page did not start: %s", esp_err_to_name(e));
        return;
    }
    static const httpd_uri_t uris[] = {
        { .uri = "/", .method = HTTP_GET, .handler = root_get },
        { .uri = "/save", .method = HTTP_POST, .handler = save_post },
        { .uri = "/reset", .method = HTTP_POST, .handler = reset_post },
        { .uri = "/reboot", .method = HTTP_POST, .handler = reboot_post },
        { .uri = "/log", .method = HTTP_GET, .handler = log_get },
        { .uri = "/events", .method = HTTP_GET, .handler = events_get },
        { .uri = "/log.txt", .method = HTTP_GET, .handler = log_file_get },
    };
    for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); i++)
    {
        (void)httpd_register_uri_handler(srv, &uris[i]);
    }
    ESP_LOGW(TAG, "settings page at http://192.168.4.1/ (user \"%s\"), reachable from the access point only", NODE_PORTAL_USER);
}
