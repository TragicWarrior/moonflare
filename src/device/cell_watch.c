/*
 * The cell-low SMS watch.  See cell_watch.h: the decision is pure and
 * lives at the top; the rest walks the live modules once a pass, reads
 * each Textbelt module's alert settings, and texts the alert numbers
 * through mf_devices_action()'s "notify" when a cell is due.  A send that
 * is refused (409: busy, over the cap, offline) is not stamped, so a
 * later pass retries it -- and says so once, not on every tick.
 */

#include "cell_watch.h"

#include "device.h"

#include <cJSON.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <syslog.h>
#include <time.h>

void mf_log(int prio, const char *fmt, ...);

#define WATCH_SRC_MAX   4        /* Textbelt modules with a watch */
#define WATCH_BAT_MAX   32       /* modules with cells to scan */
#define WATCH_CELLS_MAX 24       /* cells scanned per battery */
#define WATCH_ENTRIES   256      /* (textbelt, battery, cell) timers */

/* ---- the decision (pure) ------------------------------------------------ */

void mf_watch_read(mf_watch_state_t *st, double voltage_v, double threshold_v)
{
    if (voltage_v >= threshold_v)
        st->healthy = 1;
}

int mf_watch_due(const mf_watch_state_t *st, double voltage_v,
                 double threshold_v, double cadence_s, double now)
{
    if (!(voltage_v < threshold_v))
        return 0;               /* at or above: nothing to say */
    if (!st->alerted || st->healthy)
        return 1;               /* first crossing, or after a recovery */
    return now - st->last_alert >= cadence_s;
}

void mf_watch_sent(mf_watch_state_t *st, double now)
{
    st->alerted = 1;
    st->healthy = 0;
    st->last_alert = now;
}

/* ---- one pass over the live modules -------------------------------------- */

typedef struct {
    char   uuid[MF_UUID_LEN];
    char   to[160];              /* the stored list, as the notify's "to" */
    double low_v;
    double cadence_s;
} watch_src_t;

typedef struct {
    watch_src_t src[WATCH_SRC_MAX];
    int n;
} watch_srcs_t;

/* A live Textbelt module with a watch: a threshold above 0 and numbers to
 * text.  The timers are in the module's settings, re-read every pass, so
 * changes take effect at once. */
static int collect_src(const mf_devinfo_t *d, void *arg)
{
    watch_srcs_t *out = arg;
    char buf[8192];
    cJSON *s;
    const cJSON *v;
    double low = 0.0;
    int cad = 30;
    const char *to;

    if (!d->driver || strcmp(d->driver, "textbelt") != 0 ||
        !(d->caps & MF_CAP_NOTIFY) || out->n >= WATCH_SRC_MAX)
        return 0;
    if (mf_devices_get_settings(d->uuid, buf, sizeof(buf)) != 200)
        return 0;
    s = cJSON_Parse(buf);
    if (!s)
        return 0;
    v = cJSON_GetObjectItemCaseSensitive(s, "textbelt.cell_low_v");
    if (cJSON_IsNumber(v))
        low = v->valuedouble;
    v = cJSON_GetObjectItemCaseSensitive(s, "textbelt.cadence_min");
    if (cJSON_IsNumber(v))
        cad = (int)v->valuedouble;
    v = cJSON_GetObjectItemCaseSensitive(s, "textbelt.to");
    to = cJSON_IsString(v) ? v->valuestring : NULL;
    if (!(low > 0.0) || !to || !to[0])
    {
        cJSON_Delete(s);
        return 0;                /* the plugin stores "" when the list is empty */
    }
    snprintf(out->src[out->n].uuid, MF_UUID_LEN, "%s", d->uuid ? d->uuid : "");
    snprintf(out->src[out->n].to, sizeof(out->src[out->n].to), "%s", to);
    out->src[out->n].low_v = low;
    out->src[out->n].cadence_s =
        (cad < 1 || cad > 1440 ? 30 : cad) * 60.0;
    out->n++;
    cJSON_Delete(s);
    return 0;
}

typedef struct {
    char   uuid[MF_UUID_LEN];
    char   name[64];
    int    ncells;
    int    index[WATCH_CELLS_MAX];
    double volt[WATCH_CELLS_MAX];
} watch_bat_t;

typedef struct {
    watch_bat_t bat[WATCH_BAT_MAX];
    int n;
} watch_bats_t;

/* A live, online module whose reading has cells.  Chargers, inverters and
 * anything without a "cells" array never get here. */
static int collect_bat(const mf_devinfo_t *d, void *arg)
{
    watch_bats_t *out = arg;
    cJSON *root, *cells, *it;
    watch_bat_t *b;
    int pos = 0;

    if (!d->online || !d->reading_json || out->n >= WATCH_BAT_MAX)
        return 0;
    root = cJSON_Parse(d->reading_json);
    if (!root)
        return 0;
    cells = cJSON_GetObjectItemCaseSensitive(root, "cells");
    if (cJSON_IsArray(cells))
    {
        b = &out->bat[out->n];
        memset(b, 0, sizeof(*b));
        snprintf(b->uuid, sizeof(b->uuid), "%s", d->uuid ? d->uuid : "");
        snprintf(b->name, sizeof(b->name), "%s", d->name ? d->name : "?");
        cJSON_ArrayForEach(it, cells)
        {
            const cJSON *vi = cJSON_GetObjectItemCaseSensitive(it, "voltage_v");
            const cJSON *ii = cJSON_GetObjectItemCaseSensitive(it, "index");

            if (pos < WATCH_CELLS_MAX && cJSON_IsNumber(vi))
            {
                b->index[b->ncells] = cJSON_IsNumber(ii)
                    ? (int)ii->valuedouble : pos + 1;
                b->volt[b->ncells] = vi->valuedouble;
                b->ncells++;
            }
            pos++;
        }
        if (b->ncells)
            out->n++;
    }
    cJSON_Delete(root);
    return 0;
}

/* ---- the timers ---------------------------------------------------------- */

typedef struct {
    char tb_uuid[MF_UUID_LEN];
    char bat_uuid[MF_UUID_LEN];
    int  cell;
    mf_watch_state_t st;
    int  err_logged;            /* the last send failure was said once */
} watch_entry_t;

static watch_entry_t g_watch[WATCH_ENTRIES];

static watch_entry_t *entry_find(const char *tb, const char *bat, int cell)
{
    int i;

    for (i = 0; i < WATCH_ENTRIES; i++)
        if (g_watch[i].tb_uuid[0] &&
            strcmp(g_watch[i].tb_uuid, tb) == 0 &&
            strcmp(g_watch[i].bat_uuid, bat) == 0 &&
            g_watch[i].cell == cell)
            return &g_watch[i];
    return NULL;
}

static watch_entry_t *entry_new(const char *tb, const char *bat, int cell)
{
    int i;

    for (i = 0; i < WATCH_ENTRIES; i++)
        if (!g_watch[i].tb_uuid[0])
        {
            memset(&g_watch[i], 0, sizeof(g_watch[i]));
            snprintf(g_watch[i].tb_uuid, sizeof(g_watch[i].tb_uuid), "%s", tb);
            snprintf(g_watch[i].bat_uuid, sizeof(g_watch[i].bat_uuid), "%s", bat);
            g_watch[i].cell = cell;
            return &g_watch[i];
        }
    return NULL;                /* the table is full: this cell goes unwatched */
}

static void send_alert(watch_entry_t *e, const char *to, const char *bat_name,
                       int cell, double volt, double low_v, double now)
{
    char msg[192], err[160];
    cJSON *b = cJSON_CreateObject();
    char *payload;
    int rc;

    if (!b)
        return;
    snprintf(msg, sizeof(msg), "Moon Flare: %s cell %d is %.3f V, below %.3f V.",
             bat_name, cell, volt, low_v);
    cJSON_AddStringToObject(b, "to", to);
    cJSON_AddStringToObject(b, "message", msg);
    payload = cJSON_PrintUnformatted(b);
    cJSON_Delete(b);
    if (!payload)
        return;
    rc = mf_devices_action(e->tb_uuid, "notify", payload, err, sizeof(err));
    free(payload);
    if (rc == 200)
    {
        mf_watch_sent(&e->st, now);
        e->err_logged = 0;
        mf_log(LOG_INFO, "cell watch: texted the alert numbers about %s cell %d"
               " (%.3f V below %.3f V)", bat_name, cell, volt, low_v);
    }
    else if (!e->err_logged)
    {
        /* Not stamped: a later pass retries.  Say it once, not every tick. */
        e->err_logged = 1;
        mf_log(LOG_WARNING, "cell watch: could not text about %s cell %d"
               " (%.3f V): %s", bat_name, cell, volt,
               err[0] ? err : "the pathway is busy");
    }
}

static double mono_now(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

void mf_cell_watch_step(void)
{
    watch_srcs_t srcs;
    watch_bats_t bats;
    double now;
    int s, b, i;

    memset(&srcs, 0, sizeof(srcs));
    memset(&bats, 0, sizeof(bats));
    (void)mf_devices_visit_live(collect_src, &srcs);
    if (!srcs.n)
        return;
    (void)mf_devices_visit_live(collect_bat, &bats);
    if (!bats.n)
        return;
    now = mono_now();
    for (s = 0; s < srcs.n; s++)
    {
        for (b = 0; b < bats.n; b++)
        {
            watch_bat_t *bat = &bats.bat[b];

            for (i = 0; i < bat->ncells; i++)
            {
                watch_entry_t *e = entry_find(srcs.src[s].uuid, bat->uuid,
                                              bat->index[i]);

                if (!e)
                    e = entry_new(srcs.src[s].uuid, bat->uuid, bat->index[i]);
                if (!e)
                    continue;
                mf_watch_read(&e->st, bat->volt[i], srcs.src[s].low_v);
                if (mf_watch_due(&e->st, bat->volt[i], srcs.src[s].low_v,
                                 srcs.src[s].cadence_s, now))
                    send_alert(e, srcs.src[s].to, bat->name, bat->index[i],
                               bat->volt[i], srcs.src[s].low_v, now);
            }
        }
    }
}