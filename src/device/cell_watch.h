#ifndef MF_CELL_WATCH_H
#define MF_CELL_WATCH_H

/*
 * The cell-low SMS watch: the daemon's half of the Textbelt module's alert
 * settings (textbelt.to, textbelt.cell_low_v, textbelt.cadence_min).  On
 * every main-loop pass it scans the live modules' battery cells and texts
 * the alert numbers when a cell is strictly below the threshold: once per
 * low cell per cadence window -- first crossing, recovery-then-crossing,
 * or the window elapsed.  Each (textbelt module, battery, cell) has its
 * own timer, in memory only: a restart may text a still-low cell once
 * more, and no phone number reaches the history.
 *
 * The decision (mf_watch_read / mf_watch_due / mf_watch_sent) is pure, so
 * tests/test_cell_watch.c runs it without the daemon around it.
 */

typedef struct {
    int    alerted;       /* a text went out for this cell */
    int    healthy;       /* seen at/above the threshold since then */
    double last_alert;    /* CLOCK_MONOTONIC seconds; 0 = never */
} mf_watch_state_t;

/* What one reading of a cell says: at or above the threshold the cell has
 * recovered, whatever the decision turns out to be. */
void mf_watch_read(mf_watch_state_t *st, double voltage_v, double threshold_v);

/* 1 when the cell should be alerted now: strictly below the threshold
 * (equality does not trip), and either new (never alerted), recovered
 * since the last alert, or the cadence window (cadence_s) has passed. */
int mf_watch_due(const mf_watch_state_t *st, double voltage_v,
                 double threshold_v, double cadence_s, double now);

/* Record a text that was accepted at `now`. */
void mf_watch_sent(mf_watch_state_t *st, double now);

/* One pass of the watch; called from the daemon's main loop, after the
 * devices have stepped. */
void mf_cell_watch_step(void);

#endif