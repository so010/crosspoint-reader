# Home Assistant dashboard (fork only)

This fork can show one Home Assistant dashboard on the device as a live list
and control simple entities with the buttons. The feature is not part of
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
| Back | Leave the option list, or leave the dashboard |

What **Confirm** does depends on the entity:

| Entity | Row shows | Confirm |
| --- | --- | --- |
| `light`, `switch`, `input_boolean`, `fan` | a switch | Turns it off when it is on, on when it is off |
| `script` | Run / Running | Runs the script |
| `scene` | Activate | Activates the scene |
| `button`, `input_button` | Press | Presses the button |
| `select`, `input_select` | the current option | Opens the list of options (at most 64), with the current one in bold; Confirm picks one, Back keeps the current one |
| anything else | its state | Nothing |

The footer shows **Select** only on rows that react to Confirm. Rows whose
entity is `unavailable` do not react.

After a switch or option change the row is redrawn as soon as Home Assistant
reports the new state. For scripts, scenes and buttons the header shows
**Done** for a few seconds. The header can also show:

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
| Could not load the dashboard… | The connection dropped twice while loading, most likely because the dashboard is larger than 15 KB |
| Reconnecting... (header) | The connection was lost; the device retries with a growing delay up to one minute |

## Limits

- One dashboard per settings file, over plain `http://` on the local network.
  The token and all values cross the network unencrypted.
- The WebSocket library accepts messages up to 15 KB, which limits the size of
  the dashboard configuration.
- Cards are read only for their `entity` and `entities` settings. Cards
  without them (markdown, plain pictures) are skipped. Graph and map cards
  list their entities with the current values.
- Covers, climate and light brightness are not controllable yet.
