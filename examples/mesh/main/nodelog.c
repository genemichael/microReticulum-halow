/*
 * The newest console lines, kept in memory so the settings page can show them. Opening the
 * USB serial port restarts the board, so this is the way to read the log without doing that.
 *
 * Lines come from two places: ESP-IDF log calls (through the log hook) and node_printf(),
 * which the Reticulum side uses in place of printf. Lines printed by the HaLow driver with
 * plain printf are not captured.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_log.h"

#include "node.h"

#define RING_BYTES (256 * 1024)  /* about half an hour of console lines at the usual rate */
#define EVENT_BYTES (16 * 1024)  /* starts, joins, leaves, settings changes: these are rare */
#define LINE_BYTES 512

typedef struct {
    char *buf;            /* circular: len bytes ending just before head */
    size_t size, head, len;
} ring_t;

static ring_t s_log, s_events;
static char s_line[LINE_BYTES];
static SemaphoreHandle_t s_mux;
static vprintf_like_t s_prev;

static void ring_add(ring_t *r, const char *t, size_t n)
{
    if (r->buf == NULL)
    {
        return;
    }
    for (size_t i = 0; i < n; i++)
    {
        if (t[i] == '\r')
        {
            continue;
        }
        r->buf[r->head] = t[i];
        r->head = (r->head + 1) % r->size;
        if (r->len < r->size)
        {
            r->len++;
        }
    }
}

/* Lines worth keeping long after the status lines have pushed them out of the log. */
static bool is_event(const char *line)
{
    static const char *const words[] = {
        "reason for this restart", "restarting", "client joined", "client left", "TCP client",
        "node-cfg", "portal:", "access point", "settings", "identity", "Guru", "abort(",
    };
    for (size_t i = 0; i < sizeof(words) / sizeof(words[0]); i++)
    {
        if (strstr(line, words[i]) != NULL)
        {
            return true;
        }
    }
    return false;
}

static void add_locked(const char *t, size_t n)
{
    ring_add(&s_log, t, n);
    if (is_event(t))
    {
        ring_add(&s_events, t, n);
    }
}

static void add_fmt(const char *fmt, va_list ap)
{
    if (s_mux == NULL || xPortInIsrContext())
    {
        return;
    }
    if (xSemaphoreTake(s_mux, pdMS_TO_TICKS(20)) != pdTRUE)
    {
        return;
    }
    int n = vsnprintf(s_line, sizeof(s_line), fmt, ap);
    if (n > 0)
    {
        add_locked(s_line, (size_t)n < sizeof(s_line) ? (size_t)n : sizeof(s_line) - 1);
    }
    xSemaphoreGive(s_mux);
}

static int log_hook(const char *fmt, va_list ap)
{
    va_list copy;
    va_copy(copy, ap);
    add_fmt(fmt, copy);
    va_end(copy);
    return s_prev ? s_prev(fmt, ap) : vprintf(fmt, ap);
}

void node_log_init(void)
{
    s_log.buf = malloc(RING_BYTES);
    s_log.size = RING_BYTES;
    s_events.buf = malloc(EVENT_BYTES);
    s_events.size = EVENT_BYTES;
    if (s_log.buf == NULL)
    {
        return;
    }
    s_mux = xSemaphoreCreateMutex();
    s_prev = esp_log_set_vprintf(log_hook);
}

int node_printf(const char *fmt, ...)
{
    va_list ap, copy;
    va_start(ap, fmt);
    va_copy(copy, ap);
    add_fmt(fmt, copy);
    va_end(copy);
    int n = vprintf(fmt, ap);
    va_end(ap);
    return n;
}

/* Status lines: every one goes into the log kept in memory, and only some reach the USB
 * console, so the console stays readable while the settings page keeps the detail. */
void node_status(bool serial, const char *fmt, ...)
{
    va_list ap, copy;
    va_start(ap, fmt);
    va_copy(copy, ap);
    add_fmt(fmt, copy);
    va_end(copy);
    if (serial)
    {
        vprintf(fmt, ap);
    }
    va_end(ap);
}

static size_t ring_copy(const ring_t *r, char *out, size_t max)
{
    if (s_mux == NULL || r->buf == NULL || max == 0 || xSemaphoreTake(s_mux, pdMS_TO_TICKS(200)) != pdTRUE)
    {
        return 0;
    }
    size_t n = r->len < max ? r->len : max;
    size_t start = (r->head + r->size - n) % r->size; /* the newest n bytes */
    size_t first = r->size - start;                   /* bytes before the buffer wraps */
    if (first > n)
    {
        first = n;
    }
    memcpy(out, r->buf + start, first);
    memcpy(out + first, r->buf, n - first);
    xSemaphoreGive(s_mux);
    return n;
}

size_t node_log_size(void) { return RING_BYTES; }
size_t node_log_copy(char *out, size_t max) { return ring_copy(&s_log, out, max); }
size_t node_events_size(void) { return EVENT_BYTES; }
size_t node_events_copy(char *out, size_t max) { return ring_copy(&s_events, out, max); }

bool node_log_last(const char *needle, char *out, size_t max)
{
    if (max == 0)
    {
        return false;
    }
    out[0] = 0;
    char *buf = malloc(RING_BYTES + 1);
    if (buf == NULL)
    {
        return false;
    }
    size_t n = node_log_copy(buf, RING_BYTES);
    buf[n] = 0;
    bool found = false;
    /* Walk back line by line from the end. */
    char *end = buf + n;
    while (end > buf && !found)
    {
        char *nl = end - 1;
        while (nl > buf && nl[-1] != '\n')
        {
            nl--;
        }
        char saved = *end;
        *end = 0;
        if (strstr(nl, needle) != NULL)
        {
            size_t len = (size_t)(end - nl);
            while (len > 0 && nl[len - 1] == '\n')
            {
                len--;
            }
            if (len >= max)
            {
                len = max - 1;
            }
            memcpy(out, nl, len);
            out[len] = 0;
            found = true;
        }
        *end = saved;
        end = nl;
    }
    free(buf);
    return found;
}
