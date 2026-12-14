# Moon Flare

Linux C11 daemon + libviper/VDK TUI for a mixed energy site: batteries, chargers, and inverters (Magnum, read-only so far).

Phase-1 design: [`docs/design.md`](docs/design.md).

Existing prototypes stay running until soak is done:

- `xd-battery` — TBD/XD BMS over RS485 (`xd_bmsd` :5252)
- `jkbms-tui` — JK BMS over BLE (`jkbmsd` :5253)

Moon Flare’s daemon listens on **:5250** (plain HTTP REST). It does not bind 5252 or 5253 and does not replace those units. The TUI is a VDK app (llama-chess menubar pattern). All views must render at **80×25**.

## Build

Linux, with CMake 3.14 or newer, a C11 compiler and pkg-config. On Debian or Ubuntu:

```
sudo apt install build-essential cmake pkg-config git \
    libncurses-dev libsystemd-dev libsqlite3-dev libcurl4-openssl-dev zlib1g-dev
```

libcurl and zlib are for the weather.gov and Textbelt plugins, which are skipped without them. Without `libsqlite3-dev` the daemon links the system's `libsqlite3.so.0` with a bundled header. Console mouse support talks to the gpm daemon directly; `libgpm-dev` is not used.

The TUI is built on [libviper](https://github.com/TragicWarrior/libviper) 12.0.0 or newer. Clone it beside Moon Flare and build it in place; Moon Flare builds against that checkout and does not need libviper installed:

```
git clone https://github.com/TragicWarrior/libviper.git
git clone https://github.com/TragicWarrior/moonflare.git
(cd libviper && cmake . && make)
cd moonflare
cmake -S . -B build && cmake --build build && ctest --test-dir build --output-on-failure
```

For a libviper somewhere else, configure with `-DLIBVIPER_SOURCE_DIR=/path/to/libviper`. If libviper is missing, older than 12.0.0, or not rebuilt since its last `git pull`, the configure step stops and says what to run.

## Binaries

| Name | Role |
| --- | --- |
| `moonflared` | daemon (`--listen 127.0.0.1:5250 --foreground`) |
| `moonflare-tui` | TUI (`--connect 127.0.0.1:5250`; F10 menubar) |
| `moonflare-cli` | command-line client and read-only MCP server (`--mcp`) |
| `mf_gatt` | BlueZ helper (`$prefix/libexec/mf_gatt`; never `$PATH`) |
| `mf_magnum_dump` | Magnum RS-485 bus viewer and recorder (read-only; like pymagnum's `magtest`) |

Plugins (`libmf_charger_classic.so`, `libmf_battery_xd.so`, `libmf_battery_jk.so`, `libmf_inverter_magnum.so`, `libmf_service_weathergov.so`, `libmf_service_textbelt.so`) live in one `--plugin-dir` (default `$prefix/lib/moon-flare`, which is `/usr/local/lib/moon-flare` unless you set `CMAKE_INSTALL_PREFIX`). The build tree splits them under `build/*_plugins/` so tests load one driver at a time. The demo plugin (`libmf_demo.so`, a fake battery and charger for development) is built but not installed unless you configure with `-DMF_INSTALL_DEMO=ON`; to use it without installing, point `--plugin-dir` at `build/demo_plugins`.

To write your own plugin (a new battery, charger, inverter or service), see [PLUGINS.md](PLUGINS.md): the plugin ABI, the event loop, configuration and settings, readings, history capture and a complete example.

The weather.gov service plugin (`libmf_service_weathergov.so`) needs libcurl: install `libcurl4-openssl-dev` to build it (it is skipped otherwise), and the target needs the `libcurl4` runtime. Add it with Modules → Add Module; it asks for a ZIP code and a contact email for the NWS User-Agent. It feeds the dashboard's Info panel: the current conditions, the next day and night forecast on one line (`Day 92F  Night 72F`), today's sunrise and sunset, and the station and time of the observation. Sunrise and sunset come from weather.gov's `/points` reply, which the plugin fetches again just after local midnight. ZIP codes are looked up offline in `data/zcta.txt` (Census Bureau ZIP centroids, installed to `share/moon-flare/zcta.txt`); the plugin checks census.gov for a newer yearly table every `weather.zip_update_days` days (default 7) and keeps updates in `/var/lib/moonflare/weathergov/`.

## Install

`sudo cmake --install build` puts the binaries in `$prefix/bin` (`$prefix` is `CMAKE_INSTALL_PREFIX`, default `/usr/local`), the plugins in `$prefix/lib/moon-flare` along with the TUI's own copy of libvdk, `mf_gatt` in `$prefix/libexec`, and the unit + examples in `$prefix/share/moon-flare`. The daemon's default plugin directory and `mf_gatt` path follow the prefix, so the example config does not set them. **It does not install or enable a systemd unit.** Copy those yourself:

```
sudo mkdir -p /etc/moonflare
sudo cp /usr/local/share/moon-flare/moonflared.json.example /etc/moonflare/moonflared.json
sudo cp /usr/local/share/moon-flare/moonflare.json.example /etc/moonflare/moonflare.json
sudo cp /usr/local/share/moon-flare/moonflared.service /etc/systemd/system/
sudo systemctl daemon-reload
```

The unit runs the daemon as the user who configured the build, with whichever of the `dialout` (or `uucp`) and `bluetooth` groups the system has, for serial adapters and BlueZ. To choose, configure with `-DMF_SERVICE_USER=<user>` and `-DMF_SERVICE_GROUPS="<groups>"`, or edit the copy in `/etc/systemd/system`.

Do not `systemctl enable --now moonflared` until the soak stage below matches the live site. The example config enables **Classic only**; `pack-xd` and `pack-jk` are `"enabled": false` so an accidental start cannot steal ttyUSB0 or the JK MAC from `xd_bmsd` / `jkbmsd`. The two Magnum taps (`magnum-1`, `magnum-2`) are disabled too, and carry placeholder adapter serials.

Config search (daemon `moonflared.json`, TUI `moonflare.json`): `--config`, then `~/.config/moonflare/`, then `/etc/moonflare/`. systemd `StateDirectory=moonflare` is `/var/lib/moonflare` (history + the daemon's working config).

### Where the daemon keeps its config

The daemon owns its working config at `/var/lib/moonflare/moonflared.json` (`$STATE_DIRECTORY/moonflared.json` under systemd). On its first start it seeds that file from `/etc/moonflare/moonflared.json` (or `--config`), plus any older `settings.json` overlay. From then on it reads only the state file, and saves the whole thing whenever something changes: module settings, the active flag, and modules added or removed with Modules → Add Module / Remove Module in the TUI.

`/etc/moonflare/moonflared.json` is only the first-run seed after that. To apply an edit to it, stop the daemon, move `/var/lib/moonflare/moonflared.json` aside, and start it again; it reseeds from `/etc`. The state file is mode 0600 because it holds JK app passcodes. If it ever fails to parse, the daemon renames it to `moonflared.json.bad` and reseeds.

## System totals

The dashboard's System panel (and `moonflare-cli --status`, and the MCP `status` tool) shows site-wide Input, Capacity, Discharge and Load. Only modules marked **active** count. A module that reports readings but isn't wired into the system (a pack on the bench, say) can stay enabled but inactive: select it on the dashboard and press **Space**, or `PUT /api/v1/devices/{id}/settings` with `{"active": false}`. The flag persists across restarts.

**Discharge** is what the counted packs themselves report: `system.discharge_w` coming out and `system.charge_w` going in. On the dashboard the two share one bar, since a bank does one or the other. It shows the net of the two: bright yellow and named Discharge while the bank gives, green and named Charge while it takes.

**Load** is what the site is using. There are two ways to work it out, and **File → General → Load** picks one for the TUI (`load_source` in `moonflare.json`):

| Choice | Load |
| --- | --- |
| **Inverter draw** (default) | What the counted inverters draw from the DC side while they invert, summed: the watts the dashboard shows beside each inverter, so the rows add up to the meter. Phantom inverters count like any other. It includes the inverters' own losses, and reads 0 while they pass grid power through. It needs every counted inverter to report its draw; until then the meter uses the other figure and says so. |
| **Net of batteries** | Input + discharge − charge, never below 0: what the chargers bring in and the packs give, less what the packs take. It misses grid power passed through. |

`/api/v1/status` gives both as `system.load_inverter_w` (`null` unless every counted inverter reports) and `system.load_net_w`, and the preferred one as `system.load_w` with `system.load_source` (`"inverters"` or `"net"`); `moonflare-cli --status` and the MCP `status` tool show that one. `system.discharge_source` is always `"batteries"` now. `system.inverter_output_w` is the same DC draw, and `system.inverter_ac_out_w` sums the inverters' AC output (volts × amps out, `null` unless every counted one reports it). A Magnum reports AC amps in whole numbers, so that sum is coarse, about 60 W either way per inverter.

The full scale of the Input meter (and of Discharge for the CLI and MCP) comes from `moonflared.json`:

```json
"system": { "input_max_w": 3500, "discharge_max_w": 3000 }
```

In the TUI, the Discharge meter's full scale is a display preference, chosen in **File → General → Discharge**:

| Choice | Full scale |
| --- | --- |
| **Auto** (default) | The highest flow seen from this daemon, in or out, rounded up to 500 W. The TUI remembers it between runs in `~/.local/state/moonflare/tui-state.json` (under `$XDG_STATE_HOME` when set). **Reset Peak** forgets it. |
| **Battery limits** | What the counted packs can deliver: each BMS's maximum discharge current times pack voltage, summed, and rounded to 100 W. JK reports its limit; XD doesn't. |
| **Inverter ratings** | The counted inverters' continuous ratings, summed. Magnum's comes from the model: an MS4448PAE is 4400 W. |
| **Fixed watts** | The **Watts** you enter. |

The scale applies to the bar in both directions. The line under the choice says what it gives right now. Battery limits and Inverter ratings count only when every counted pack or inverter reports one, and until then the scale uses Auto (so does Fixed without watts). A fixed or known scale that is exceeded reads `3508 W (above 3000 W)`. The Load meter's full scale is the inverter ratings when known, else the highest load seen this session. **File → Save config** keeps the choices in `moonflare.json` (`discharge_scale`, `discharge_scale_w`, `load_source`). `/api/v1/status` reports the two sums as `system.battery_limit_w` and `system.inverter_rated_w` (`null` while unknown).

## Phantom modules

A phantom module stands in for a unit that is wired into the system but that moonflared cannot reach: a second XD pack on a bus the daemon has no port for, say. It *shadows* one or more real modules of the same class and reports their average, so it counts toward the System totals as if it were measured.

- Add one with **Modules → Add Module** and pick `battery phantom` (or `charger phantom`, `inverter phantom`). The form asks for a name and **Shadows**: a checklist of the real modules of the same class (Space toggles). Phantoms and the phantom itself are never offered.
- Its reading is the average of the shadowed modules that are **active and online**, recomputed every poll interval (2 s by default): numbers are averaged (per cell and per temperature sensor too); text and on/off values come from the first. With none active and online, the phantom is offline and says why ("shadowed XD Battery is inactive").
- It counts toward the totals like any module of its class while it is active (**Space** toggles it). It records no history, so it has no Capture Interval, Keep History or Graph Interval settings, and it has no actions (no MOSFET switches).
- The dashboard and the Modules menu mark it with `≈` at the right edge of its row (`~` without UTF-8), its pack view says `phantom of: XD Battery`, and `/api/v1/status`, `moonflare-cli` and the MCP `status` tool report `"driver": "phantom"` with `"phantom_of": [...]`.
- Over REST: `POST /api/v1/devices` with `{"name": "XD Battery 2", "kind": "battery", "driver": "phantom", "phantom.shadows": "<uuid>[,<uuid>...]"}`, and `PUT .../settings` with `{"phantom.shadows": "..."}` to change them. Shadows must be real modules of the same class.

## Magnum inverters

`libmf_inverter_magnum.so` reads Magnum Energy inverters from passive RS-485 taps, one module per tap. It also reads the remote, router, AGS, BMK and PT-100 on the same network. It is a C port of [pymagnum](https://github.com/CharlesGodwin/pymagnum).

- **Read-only.** It never writes to the bus.
- **Stable paths only.** It opens only `/dev/serial/by-id/` paths, never `/dev/ttyUSBn` (the XD BMS owns `/dev/ttyUSB0`).
- **One reader per port.** It won't open a port that another module has open or another reader has locked.

`mf_magnum_dump` watches a tap the way pymagnum's `magtest` does, and records captures for replay.

On the dashboard each inverter shows its DC watts, and Enter opens the inverter view: DC volts, amps and watts, mode and fault, AC in and out, temperatures, model and stack role, the remote's charger settings, and a Power History chart. An inverter that has no tap yet (the second of a parallel stack, say) can be a phantom that shadows the first. Inverters don't count toward the System totals yet. [docs/magnum.md](docs/magnum.md) covers:
- setting up a tap;
- every reading field, with its pymagnum name;
- what the offline messages mean;
- what is still planned, including the totals.

## Textbelt SMS alerts

`libmf_service_textbelt.so` (kind `service`, driver `textbelt`) sends text messages through [Textbelt](https://textbelt.com). It needs libcurl to build, like the weather plugin.

It is a *notification pathway*: it advertises the `notify` capability. A script can send alerts through it with the `notify` action; see [PLUGINS.md](PLUGINS.md), *Notification pathways*. The action's recipients are the caller's to choose -- `to` stays required. On top of that, the module's settings hold a list of numbers of its own, for the daemon's cell-low watch: when a battery cell drops below a threshold the daemon texts those numbers, without a script and without a rules engine.

Add it with **Modules → Add Module → service textbelt**. Its settings:

| Setting | Key | Meaning |
| --- | --- | --- |
| **API Key** | `textbelt.key` | From textbelt.com. A secret: the settings, `GET /api/v1/config` and the TUI show it masked (`********` and its last four characters). Only the daemon's state file, which is mode 0600, holds it in full. |
| **Max Texts/Hour** | `textbelt.max_per_hour` | Default 20; 0 means no limit. The REST API has no authentication, so the cap protects your credits. |
| **Alert numbers** | `textbelt.to` | Comma-separated, up to 8. Where the cell-low watch sends its warnings. Empty means the watch sends nothing. |
| **Cell alert below** | `textbelt.cell_low_v` | Volts; 0 (the default) turns the watch off. A cell strictly below it is the alert. |
| **Alert every** | `textbelt.cadence_min` | Whole minutes between repeat warnings for the same cell: default 30, from 1 to 1440. |
| **Check Credits** | the poll interval | How often it asks Textbelt how many credits are left: default 3600 s, at least 60. |

The watch runs in the daemon: on every main-loop pass it looks at the cells of every online battery module, and for each cell strictly below **Cell alert below** it texts every **Alert numbers** -- "Moon Flare: JK-1 cell 7 is 2.842 V, below 3.000 V." -- at most once per **Alert every** window, per cell (module, battery, cell index). A cell that recovers above the threshold and falls again warns at once; a charger or inverter, having no cells, is left alone. Warnings count against the hourly cap, and a refused one (busy, over the cap, offline) is retried on a later pass. The timers live in memory only: after a restart a still-low cell may be texted once more, and no phone number is ever written into the history.

**Send Test SMS**, a row in its settings, asks for a phone number and texts it a test message. The result shows when it's done, for example "Sent to ***2222. 38 credits left." A test costs a credit.

**Credits left** come with every reply from Textbelt. The module also checks them when it starts, when the key changes, and every Check Credits interval. They appear on the dashboard's Services card, in `moonflare-cli --status`, and as Credits Left and Last Text in its settings.

It goes **offline** when:
- there is no key;
- Textbelt doesn't know the key;
- textbelt.com can't be reached;
- no credits are left.

As with any module, the reason is shown.

Over REST (`.../actions/` is short for `/api/v1/devices/{id}/actions/`):
- `POST .../actions/test` with `{"to": "5551234567"}` sends a test;
- `POST .../actions/notify` with `{"message": "...", "title": "...", "to": "..."}` sends an alert. `to` is required: a number, a comma-separated list, or an array (up to 8). US and Canada numbers can be 10 digits; others need `+` and the country code. `title` is optional.
- `POST .../actions/refresh` checks the credits now.

The reading has:
- `channel` (`sms`) and `ready`;
- `credits_remaining` and `credits_ts`;
- `texts_sent`, `texts_failed`, `texts_queued`;
- `alert_numbers`: how many numbers the cell-low watch would text (never which);
- `last_text`: its `kind`, `to` (masked as `***1234`), `ok`, `text_id`, `error` and `ts`.

The reading never holds the key or a full phone number; the alert list lives in the module's settings, and the history never sees a watch text's number either.

## History

Each module that supports it records its readings in its own SQLite file, `/var/lib/moonflare/history/<module-uuid>.sqlite`, so modules never share a table. A plugin advertises capture in its `describe()` (`"capture"`: default and minimum interval, which reading fields become columns, which column to graph); a module whose plugin advertises none records nothing and has no Capture Interval setting. `GET /api/v1/drivers` passes the spec through, and capturing drivers and modules list `history` in their `caps`.

Each file has a `module` key/value table (uuid, name, kind, driver, created and retired times, the capture spec) and `samples(id, ts, online, reading, <declared columns>…)`. `reading` is the module's whole JSON reading, so a column a newer plugin declares can be backfilled with `json_extract`. New columns are added to an existing file automatically. Removing a module keeps its file and marks it retired.

Every capturing module must also declare a pruning policy, `retention_days`: samples older than that are deleted from its file (0 = keep forever). A capture spec without one is rejected, and the daemon logs a warning at load. Each module prunes only its own file, about once an hour, in batches of at most 500 rows per main-loop pass, so a large backlog never stalls polling or REST. SQLite reuses the freed pages, so a file stops growing once it reaches its window; it does not shrink on disk (run `VACUUM` on a stopped daemon's file to reclaim space).

Defaults:

| Module | Capture | Keep | Graph |
| --- | --- | --- | --- |
| Batteries (XD, JK) | 10 s | 60 days | `soc` |
| Chargers (Classic) | 10 s | 60 days | `power_w` |
| Inverters (Magnum) | 10 s | 60 days | `dc_power_w` |
| weather.gov | 600 s (at least 60) | 60 days | `temp_f`, plus humidity, wind, conditions, icon, station |

Change them per module in the settings form (Capture Interval, Keep History), or `PUT /api/v1/devices/{id}/settings` with `{"capture_interval_s": N}` (0 = off) or `{"retention_days": N}` (whole days, 0 = forever).

**Watermarks.** The daemon also reports, from each module's history, the 24-hour extreme that matters for its kind:

| Module | Watermark |
| --- | --- |
| Chargers | The highest `power_w` |
| Batteries | The lowest `soc` (the BMS's SOC) |
| Inverters (Magnum) | The highest `dc_power_w` while inverting, so grid charging at night doesn't count |

The TUI shows it at the right end of a line in the module's view (`24 h high 3100 W at 13:42`), `moonflare-cli -q` prints it, and `GET /api/v1/devices/{id}` and the `/api/v1/status` rows carry it as `watermarks`. A plugin declares its own in its capture spec, so others (a low for inverters or chargers, another window) are a one-line change; see [PLUGINS.md](PLUGINS.md#history-capture-and-pruning).

**Upgrading from 0.4 or earlier:** on its first start the daemon copies the old shared `/var/lib/moonflare/history.sqlite` into the per-module files, one transaction per module (so an interrupted run resumes), then renames it `history.sqlite.migrated`. Removed modules get a file too, marked retired. Delete `history.sqlite.migrated` once you are happy with the result. `history.dir` and `history.path` in `moonflared.json` move the per-module directory and the old file.

## Soak (batteryman)

Order from the design Rollout. Do not skip to JK.

| Stage | What runs | Prototypes | Notes |
| --- | --- | --- | --- |
| 1. elite-tux, no hardware | demo battery (+ optional demo charger) | untouched | Combine `build/demo_plugins/*.so` (and Classic if wanted) into one `--plugin-dir`. |
| 2. batteryman, Classic | `libmf_charger_classic.so` + demo | **keep** `xd_bmsd` and `jkbmsd` | Classic is unused by the prototypes. One Modbus TCP client — drop Local App / HA on :502 first. Confirm register 4209 and watts against `pyclassic.py`. |
| 3. XD USB | `libmf_battery_xd.so` | stop using ttyUSB0 in `xd_bmsd`, **or** leave `pack-xd` disabled | USB can be opened by two processes — do not. Prefer a recorded PTY first, then a maintenance window. |
| 4. JK BLE | `libmf_battery_jk.so` + `mf_gatt` | `systemctl stop jkbmsd` **only at this cutover** | BLE is exclusive per MAC (`28:D4:1E:A7:23:39`). Last. |
| 5. Daily driver | `moonflare-tui --connect 172.16.0.65:5250` | remain installed for rollback | Operator retires prototypes in a later phase. |

Health: `curl -sS http://127.0.0.1:5250/api/v1/health`.

systemd unit: `contrib/moonflared.service.in`, configured on batteryman as `User=bryanc`, `SupplementaryGroups=dialout bluetooth`. **Additive.** No `Conflicts=` on `xd_bmsd` / `jkbmsd`. Never `systemctl disable` those from this repo.

### Rollback

- **Demo / Classic-only:** `systemctl stop moonflared`. Prototypes were never stopped.
- **After XD USB cutover:** restore `xd_bmsd --battery ttyUSB0:/dev/ttyUSB0:9600:1` (`jkbms-tui/contrib/xd_bmsd.service`) and keep `pack-xd` `"enabled": false` (or omit it).
- **After JK BLE cutover:** `systemctl enable --now jkbmsd` so it reclaims the MAC; set `pack-jk` `"enabled": false`. Both daemons cannot own the pack.

Config write-back does not touch `xd_bmsd` argv.
