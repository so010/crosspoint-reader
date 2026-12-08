# Home Assistant dashboard (fork only)

This fork can show one Home Assistant dashboard on the device as a live list
and control its lights, switches, scripts, selects, covers and thermostats
with the buttons. The feature is not part of
upstream CrossPoint. It is only in the `x4pro-ha` build:

```sh
pio run -e x4pro-ha
```

Install the resulting `firmware.bin` from the SD card with
**Settings → System → SD Card Firmware Update**.

## Settings file

Create `/.crosspoint/homeassistant.json` on the SD card:

```json
{"url": "http://192.168.1.20:8123", "token": "<long-lived access token>", "dashboard": "dashboard-kitchen"}
```

- `url`: the address of Home Assistant. Only `http://` is supported. The
  port defaults to 8123. A `homeassistant.local` name also works.
- `token`: a long-lived access token. Create one in Home Assistant under your
  profile → **Security** → **Long-lived access tokens**.
- `dashboard`: the URL path of a dashboard you created, as shown in the
  browser address bar (`http://…:8123/dashboard-kitchen/0` → `dashboard-kitchen`).
  If `dashboard` is empty or left out, the device uses the default Overview
  dashboard. That works only after you have taken control of it in Home
  Assistant; until then Home Assistant generates it and the device cannot read it.

On first use the device replaces `token` with an obfuscated `token_obf`. This
hides the token from casual reading only; it is not encryption. The web file
manager does not serve or change this file. To change the token, edit the file
on a computer and add a new `token`; it replaces `token_obf`.

## Opening the dashboard

Open **File Transfer → Home Assistant**. The device joins Wi-Fi (the Wi-Fi
list opens if no saved network is in range), connects, and shows the
dashboard. **Back** leaves the dashboard. If Wi-Fi was used, the device turns
it off and restarts to Home, like the other Wi-Fi screens.

## What is shown

Each dashboard view is one page. A page lists the view's badges first, then
the entities of its cards and sections in order. Card titles and heading cards
become section headings. Each entity is listed once per view.

A row shows the card's name for the entity, or else its friendly name without
the words every row in its group shares (often the device name). The value is
the entity's state and unit; `...` means no state has arrived yet and `--`
means the state is unknown.

Values update live. To spare the e-ink panel, changes are collected and the
screen is redrawn at most every 5 seconds, and only when something visible
changed.

## Controls

| Button | Action |
| --- | --- |
| Up / Down | Move the selection; hold to move a page |
| Left / Right | Previous / next view, when the dashboard has more than one; otherwise move the selection |
| Confirm | Act on the selected row (see below) |
| Back | Leave a choice list, or leave the dashboard |

What **Confirm** does depends on the entity:

| Entity | Row shows | Confirm |
| --- | --- | --- |
| `switch`, `input_boolean`, `fan`, and a `light` without brightness | a switch | Turns it off when it is on, on when it is off |
| `script` | Run / Running | Runs the script |
| `scene` | Activate | Activates the scene |
| `button`, `input_button` | Press | Presses the button |
| `select`, `input_select` | the current option | Opens the list of options (at most 64) |
| dimmable `light` | the brightness, such as `40%`, or `off` (`on` when Home Assistant reports no brightness) | Opens **Off**, **On** (last brightness) and 10%, 20% … 100% |
| `cover` | the state and position, such as `open 50%` | Opens **Open**, **Close**, **Stop** and the positions 25%, 50%, 75%, as far as the cover supports them |
| `climate` | the mode and target, such as `heat 18°` | Opens the target temperatures, the modes and the presets, each under its own heading |
| anything else | its state | Nothing |

In a list the current setting is bold, and the first bold entry is selected.
For a brightness or temperature between two entries, the nearest one is bold.
**Confirm** sends the selected choice. Choosing exactly what is already set,
or pressing **Back**, sends nothing; so does **On** on a light that is on.
**Stop** is always sent. A list has at
most 64 entries.

A thermostat with a single target temperature lists temperatures from its
minimum to its maximum in its own step, or in 0.5 degrees if it reports none.
When that makes more than 40 entries, the step grows to 0.5, 1, 2, 5 or 10
degrees until the list fits, and the list starts at a multiple of the step (5°, 6°, …
rather than 4.5°, 5.5°, …). Presets are listed only when the thermostat
supports them. In a mode with a low and a high target, such as `heat_cool`,
Home Assistant may refuse a single target temperature; the header then shows
its error.

The footer shows **Select** only on rows that react to Confirm. Rows whose
entity is `unavailable` do not react.

After a switch or a choice the row is redrawn as soon as Home Assistant
reports the new state. After a script, scene, button or choice the header
shows **Done** for a few seconds. The header can also show:

- **Failed:** and a reason: Home Assistant's error message, `no reply` (no
  answer within 10 seconds; the action may still have run), `connection lost`
  or `not sent`.
- **Not connected**: the dashboard is not connected, so the action was not sent.
  It is not sent later either.
- **Busy, try again**: the previous action is still waiting for its answer;
  this press was not sent.

A toggle sends "turn on" or "turn off" for the state the screen shows, so
pressing twice does not undo the action.

## Power

- On USB power the device stays awake while the dashboard is connected or
  trying to connect. On error screens the normal sleep timeout applies.
- On battery the normal sleep timeout applies. The sleep screen keeps the
  dashboard with the sleep icon, and waking the device opens the dashboard
  again.

## Messages

| Message | Meaning |
| --- | --- |
| No Home Assistant settings file | `/.crosspoint/homeassistant.json` is missing |
| Home Assistant settings are invalid | The file is not valid JSON, `url` is missing or does not start with `http://`, or the token is missing or damaged |
| Only http:// addresses are supported | `url` starts with `https://` |
| Cannot reach Home Assistant. Still trying... | Three connection attempts failed; check the address and that the device is on the same network |
| Home Assistant rejected the token | The token is wrong, expired or deleted |
| Dashboard not found | No dashboard has that URL path; Home Assistant's reason is shown below |
| Home Assistant generates this dashboard… | `dashboard` is empty and you have not taken control of Overview, or it names a generated dashboard such as a Map dashboard |
| This dashboard shows no entities | The dashboard has no cards with entities |
| Could not load the dashboard… | The connection dropped twice while loading, most likely because the dashboard or one entity's state is larger than 15 KB |
| Reconnecting... (header) | The connection was lost; the device retries with a growing delay up to one minute |

## Limits

- One dashboard per settings file, over plain `http://` on the local network.
  The token and all values cross the network unencrypted.
- The WebSocket library accepts messages up to 15 KB. This limits the size of
  the dashboard configuration and of one entity's state with all its
  attributes; the device subscribes to each entity on its own.
- Cards are read only for their `entity` and `entities` settings. Cards
  without them (markdown, plain pictures) are skipped. Graph and map cards
  list their entities with the current values.
- Fan speed, colors, cover tilt, climate low/high ranges, humidity and fan
  modes cannot be set from the device.
