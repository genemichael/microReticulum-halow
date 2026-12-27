/*
 * Settings a user can change without reflashing, the setup button, the log kept in memory,
 * and the settings page. Shared by app_main.c, softap.c, portal.c and rns_task.cpp.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NODE_PORTAL_USER "admin"
#define NODE_FW_VERSION "0.3.3"
#define NODE_SERIAL_STATUS_S 60   /* status lines reach the USB console this often; the log on the settings page keeps every one */

typedef struct {
    bool companion;          /* true: 2.4 GHz access point and TCP server on. false: standalone, 2.4 GHz off. */
    char ssid[33];           /* access point name, 1 to 32 characters */
    char ap_pass[64];        /* access point password, empty (open) or 8 to 63 characters */
    char portal_pass[33];    /* settings page password, 1 to 32 characters */
    char mesh_id[33];        /* HaLow mesh ID, 1 to 32 characters; every node on one mesh uses the same */
    uint16_t chan;           /* HaLow S1G channel number, 1 to 255; the number also fixes the width */
} node_cfg_t;

/* nodecfg.c */
void node_cfg_init(void);                              /* call once, after nvs_flash_init() */
const node_cfg_t *node_cfg(void);                      /* the settings in use since this start */
void node_cfg_defaults(node_cfg_t *out);               /* the values compiled into the image */
bool node_cfg_valid(const node_cfg_t *c, const char **why);
bool node_cfg_save(const node_cfg_t *c);               /* takes effect at the next start */
bool node_cfg_erase(void);                             /* back to compiled values; identities are not touched */
bool node_cfg_mesh_is_builtin(void);                   /* mesh ID and channel in use are the compiled ones */
bool node_cfg_drop_mesh(void);                         /* forget the saved mesh ID and channel only */
bool node_setup_session(void);                         /* this start was asked for with the button */
bool node_ap_active(void);                             /* access point is up for this start */
bool node_using_default_ap_pass(void);
bool node_using_default_portal_pass(void);
void node_button_start(void);

/* RnodeBle.cpp */
void node_ble_pairing_open(void);                     /* let a new phone pair for a short while */

/* nodelog.c */
void node_log_init(void);
int node_printf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));  /* console and log */
void node_status(bool serial, const char *fmt, ...) __attribute__((format(printf, 2, 3)));  /* always to the log; to the console only if serial */
size_t node_log_size(void);                            /* most bytes node_log_copy can return */
size_t node_log_copy(char *out, size_t max);           /* oldest first; returns bytes written */
size_t node_events_size(void);
size_t node_events_copy(char *out, size_t max);        /* starts, restarts, joins, leaves, settings changes */
bool node_log_last(const char *needle, char *out, size_t max);  /* newest line containing needle */

/* portal.c */
void node_portal_start(void);

/* app_main.c */
void node_restart(const char *why);

#ifdef __cplusplus
}
#endif
