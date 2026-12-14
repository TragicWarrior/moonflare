/*
 * The cell-low SMS watch: the decision is pure, so these cases run it
 * directly; the pass over the live modules runs with the device table
 * stubbed out, so a fake Textbelt module and fake batteries drive
 * mf_cell_watch_step() and mf_devices_action() records what went out.
 *
 *   test_cell_watch
 */

#include "cell_watch.h"
#include "device.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static int g_fail;

#define CHECK(cond, msg) do { \
    if (!(cond)) { fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); g_fail++; } \
} while (0)

void mf_log(int prio, const char *fmt, ...)
{
    (void)prio;
    (void)fmt;
}

/* ---- the device table the watch sees ------------------------------------ */

#define TB_UUID  "tttttttt-0000-4000-8000-000000000001"
#define BAT_UUID "bbbbbbbb-0000-4000-8000-000000000001"

static char g_tb_settings[512];     /* what get_settings answers for the module */
static int  g_action_rc = 200;      /* what mf_devices_action answers */
static int  g_action_n;             /* how many times it was called */
static char g_last_action_uuid[64];
static char g_last_action[32];
static char g_last_payload[512];

static mf_devinfo_t g_devs[4];
static int g_n_devs;

int mf_devices_visit_live(int (*fn)(const mf_devinfo_t *, void *), void *arg)
{
    int i, rc;

    for (i = 0; i < g_n_devs; i++)
    {
        rc = fn(&g_devs[i], arg);
        if (rc != 0)
            return rc;
    }
    return g_n_devs;
}

int mf_devices_get_settings(const char *uuid, char *json, size_t cap)
{
    if (strcmp(uuid, TB_UUID) != 0)
        return 404;
    snprintf(json, cap, "%s", g_tb_settings);
    return 200;
}

int mf_devices_action(const char *uuid, const char *action, const char *json,
                      char *err, size_t errsz)
{
    (void)err;
    (void)errsz;
    g_action_n++;
    snprintf(g_last_action_uuid, sizeof(g_last_action_uuid), "%s", uuid);
    snprintf(g_last_action, sizeof(g_last_action), "%s", action);
    snprintf(g_last_payload, sizeof(g_last_payload), "%s", json);
    /* Like the real plugin, a notify without "to" is refused (400). */
    if (strcmp(action, "notify") == 0 && !strstr(json, "\"to\""))
        return 400;
    return g_action_rc;
}

static void add_tb(const char *settings)
{
    mf_devinfo_t *d = &g_devs[g_n_devs++];

    memset(d, 0, sizeof(*d));
    d->uuid = TB_UUID;
    d->name = "SMS Alerts";
    d->kind = "service";
    d->driver = "textbelt";
    d->online = true;
    d->caps = MF_CAP_NOTIFY;
    d->reading_json = "{}";
    snprintf(g_tb_settings, sizeof(g_tb_settings), "%s", settings);
}

static void add_bat(const char *uuid, const char *name, const char *reading)
{
    mf_devinfo_t *d = &g_devs[g_n_devs++];

    memset(d, 0, sizeof(*d));
    d->uuid = uuid;
    d->name = name;
    d->kind = "battery";
    d->driver = "jk";
    d->online = true;
    d->reading_json = reading;
}

/* ---- the decision (pure) ------------------------------------------------- */

static void test_decision(void)
{
    mf_watch_state_t st;
    const double low = 3.0, cad = 1800.0, t0 = 100000.0;

    /* First crossing: a text goes out. */
    memset(&st, 0, sizeof(st));
    mf_watch_read(&st, 2.842, low);
    CHECK(mf_watch_due(&st, 2.842, low, cad, t0), "first crossing sends");

    /* Still low inside the window: nothing. */
    mf_watch_sent(&st, t0);
    CHECK(!mf_watch_due(&st, 2.842, low, cad, t0 + cad - 1),
          "still low inside the window does not send");

    /* Still low once the window has passed: a text goes out again. */
    CHECK(mf_watch_due(&st, 2.842, low, cad, t0 + cad),
          "still low after the window sends");

    /* Recovery, then crossing again: immediate, whatever the window. */
    mf_watch_sent(&st, t0);
    mf_watch_read(&st, 3.1, low);
    CHECK(mf_watch_due(&st, 2.9, low, cad, t0 + 1),
          "recovery then crossing sends at once");

    /* Equality does not trip; at-or-above never does. */
    memset(&st, 0, sizeof(st));
    CHECK(!mf_watch_due(&st, low, low, cad, t0), "equality does not trip");
    CHECK(!mf_watch_due(&st, low + 0.1, low, cad, t0), "above does not trip");

    /* Another cell has its own timer: one cell's text says nothing about
     * the next, and its own crossing sends on its own. */
    {
        mf_watch_state_t other;

        memset(&other, 0, sizeof(other));
        mf_watch_sent(&st, t0);
        mf_watch_read(&other, 2.7, low);
        CHECK(mf_watch_due(&other, 2.7, low, cad, t0 + 1),
              "another cell is independent");
    }
}

/* ---- one pass over the live modules -------------------------------------- */

static void test_pass(void)
{
    static const char settings[] =
        "{\"name\":\"SMS Alerts\",\"textbelt.to\":\"5551111111\","
        "\"textbelt.cell_low_v\":3.0,\"textbelt.cadence_min\":30}";
    static const char reading[] =
        "{\"cells\":[{\"index\":1,\"voltage_v\":3.301,\"balancing\":false},"
        "{\"index\":7,\"voltage_v\":2.842,\"balancing\":false},"
        "{\"index\":8,\"voltage_v\":2.500,\"balancing\":false}]}";

    g_n_devs = 0;
    g_action_n = 0;
    g_action_rc = 200;
    add_tb(settings);
    add_bat(BAT_UUID, "JK-1", reading);

    /* Two texts: cells 7 and 8 are below 3.0 V; cell 1 is not. */
    mf_cell_watch_step();
    CHECK(g_action_n == 2, "a text for each low cell");
    CHECK(strcmp(g_last_action, "notify") == 0 &&
          strcmp(g_last_action_uuid, TB_UUID) == 0, "notify on the module");
    CHECK(strstr(g_last_payload, "\"to\":\"5551111111\"") != NULL,
          "the notify carries the stored list as \"to\"");
    CHECK(strstr(g_last_payload, "Moon Flare: JK-1 cell 8 is 2.500 V, "
                        "below 3.000 V.") != NULL, "the message shape");

    /* Inside the window: the next pass is quiet. */
    mf_cell_watch_step();
    mf_cell_watch_step();
    CHECK(g_action_n == 2, "the cadence holds the next pass");

    /* A refused send is not stamped: a cell that crosses while the
     * pathway is busy keeps retrying, once per pass, not once per tick
     * forever -- and goes out when the pathway accepts. */
    g_action_rc = 409;
    {
        /* a fresh low cell: cell 9 crosses while the watch is refused */
        static const char reading2[] =
            "{\"cells\":[{\"index\":1,\"voltage_v\":3.301},"
            "{\"index\":7,\"voltage_v\":2.842},"
            "{\"index\":8,\"voltage_v\":2.500},"
            "{\"index\":9,\"voltage_v\":2.100}]}";

        g_devs[1].reading_json = reading2;
    }
    mf_cell_watch_step();
    CHECK(g_action_n == 3, "a fresh crossing attempts a text");
    mf_cell_watch_step();
    CHECK(g_action_n == 4, "a refused text retries the next pass");
    g_action_rc = 200;
    mf_cell_watch_step();
    CHECK(g_action_n == 5, "the retry goes out once accepted");
    mf_cell_watch_step();
    CHECK(g_action_n == 5, "then its window holds too");
}

static void test_pass_rules(void)
{
    /* No numbers: the watch sends nothing. */
    g_n_devs = 0;
    g_action_n = 0;
    add_tb("{\"textbelt.to\":\"\",\"textbelt.cell_low_v\":3.0}");
    add_bat(BAT_UUID, "JK-1",
            "{\"cells\":[{\"index\":1,\"voltage_v\":2.0}]}");
    mf_cell_watch_step();
    CHECK(g_action_n == 0, "an empty list sends nothing");

    /* Threshold 0: the watch is off. */
    g_n_devs = 0;
    g_action_n = 0;
    add_tb("{\"textbelt.to\":\"5551111111\",\"textbelt.cell_low_v\":0}");
    add_bat(BAT_UUID, "JK-1",
            "{\"cells\":[{\"index\":1,\"voltage_v\":0.5}]}");
    mf_cell_watch_step();
    CHECK(g_action_n == 0, "a 0 threshold sends nothing");

    /* Offline battery, charger without cells: skipped. */
    g_n_devs = 0;
    g_action_n = 0;
    add_tb("{\"textbelt.to\":\"5551111111\",\"textbelt.cell_low_v\":3.0}");
    {
        mf_devinfo_t *d = &g_devs[g_n_devs++];

        memset(d, 0, sizeof(*d));
        d->uuid = "offline-1";
        d->name = "XD-1";
        d->kind = "battery";
        d->driver = "xd";
        d->online = false;
        d->reading_json = "{\"cells\":[{\"index\":1,\"voltage_v\":1.0}]}";
    }
    {
        mf_devinfo_t *d = &g_devs[g_n_devs++];

        memset(d, 0, sizeof(*d));
        d->uuid = "chg-1";
        d->name = "Charger";
        d->kind = "charger";
        d->driver = "classic";
        d->online = true;
        d->reading_json = "{\"soc\":80}";
    }
    mf_cell_watch_step();
    CHECK(g_action_n == 0, "offline modules and no-cell readings are skipped");

    /* Two batteries, one low cell each: their own timers, both text. */
    g_n_devs = 0;
    g_action_n = 0;
    g_action_rc = 200;
    add_tb("{\"textbelt.to\":\"5551111111\",\"textbelt.cell_low_v\":3.0,"
           "\"cadence_min\":30}");
    add_bat("bbbbbbbb-0000-4000-8000-000000000001", "JK-1",
            "{\"cells\":[{\"index\":2,\"voltage_v\":2.9}]}");
    add_bat("bbbbbbbb-0000-4000-8000-000000000002", "XD-1",
            "{\"cells\":[{\"index\":1,\"voltage_v\":2.5}]}");
    mf_cell_watch_step();
    CHECK(g_action_n == 2, "every low cell texts, each with its own timer");
    mf_cell_watch_step();
    CHECK(g_action_n == 2, "then both are inside their windows");
}

int main(void)
{
    test_decision();
    test_pass();
    test_pass_rules();
    if (g_fail)
    {
        fprintf(stderr, "%d failure(s)\n", g_fail);
        return 1;
    }
    printf("test_cell_watch: ok\n");
    return 0;
}