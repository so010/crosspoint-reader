# Home Assistant dashboard (fork only)

This fork can show one Home Assistant dashboard on the device as a live list
and control its lights, switches, scripts, selects, covers and thermostats
with the buttons. The feature is not part of
upstream CrossPoint. It is only in the `x4pro-ha` build:

```sh
pio run -e x4pro-ha
```

The same build also has **HA Remote**, which shows the screen of a VNC server
(see [HA Remote (VNC)](#ha-remote-vnc)).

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

## HA Remote (VNC)

**File Transfer → HA Remote** shows the screen of a VNC server in black and
white. It is meant for the
[VNC Web Browser add-on](https://github.com/MindFreeze/ha-vnc-web-browser),
which shows a Home Assistant dashboard in a browser that runs on the Home
Assistant machine. Unlike the dashboard list above, it shows every card as the
browser draws it, in black and white. On a touch device such as the X4 Pro,
a tap clicks the browser at that point and an up or down swipe scrolls it.

### Add-on settings

- Set the display's `resolution` to the screen size of the device in the
  orientation you use: `480x800` in portrait, `800x480` in landscape. A
  smaller screen is centered. If it is larger, only its top left part is shown.
- Set `depth` to `16`. With `8` the browser does not appear.
- Set `vnc_password` and restart the add-on. Without a password, anyone on
  your network can open the screen.
- The first display listens on port 5901.

### Settings file

Add a `vnc` entry to `/.crosspoint/homeassistant.json`:

```json
{"vnc": {"host": "homeassistant.local", "port": 5901, "password": "<VNC password>"}}
```

- `host`: the name or IP address of the VNC server.
- `port`: defaults to 5901.
- `password`: the add-on's `vnc_password`, written in quotes. VNC uses only
  its first 8 characters. Leave it out, or leave it empty, for a server
  without a password. On first use the device replaces it with an obfuscated
  `password_obf`, like the token.

The `vnc` entry can stand alone or next to the dashboard's `url`, `token`
and `dashboard`.

### Behavior

The device joins Wi-Fi (the Wi-Fi list opens if no saved network is in
range), logs in and shows the screen. Grays are drawn as dot patterns; very
light gray, such as the page background, becomes white. The device asks for
changes at most once a second (faster after a tap or swipe; see
[Touch](#touch)). A change is painted once the screen has been
still for 1.5 seconds, or after 5 seconds while it keeps changing (for
example during a chart animation). Every 20th paint, and every switch between
a message and the picture, uses a slower refresh that clears ghosting.

**Back** leaves the screen. The picture fills the whole screen, so there is
no header with a Back arrow: on a touch device such as the X4 Pro, swipe from
left to right; its Home key below the screen also leaves. If Wi-Fi was used,
the device turns Wi-Fi off and restarts to Home. While the device connects or logs in, it answers buttons
only after a few seconds. Sleep and wake work as for the dashboard: on USB
power the device stays awake while connected or trying to connect; on battery
the sleep screen keeps the picture, and waking opens HA Remote again.

If the server cannot be reached or the connection drops, the device shows a
message and tries again after 5 seconds, then after 10, 20, 40 and at most 60
seconds. A server that closes the connection is usually noticed within half a
minute; one that disappears
without closing it (power loss, network outage) within about a minute.

### Touch

- A tap is a left click at the same point of the server screen. Taps beside
  a smaller, centered screen do nothing.
- A swipe up or down scrolls the page where the swipe starts, like on a
  phone: swipe up to see more below. One swipe is 6 mouse wheel steps, which
  in the add-on's browser is 720 pixels. A swipe beside a smaller screen
  scrolls its middle. A swipe down that starts at the top edge opens the
  light panel, as on every screen.
- After a tap or swipe the pointer moves to the bottom left corner, so a
  hover highlight does not stay in the picture.
- For 3 seconds after a tap or swipe, the device asks for screen changes
  right away (without the one-second pause) and paints a change once the
  screen has been still for 0.3 seconds, or after 1.5 seconds while it keeps
  changing.
- Taps and swipes are sent right away, also while the screen is still
  being refreshed, so several fast taps (for example on a + button) all
  count. A tap goes to what the server shows at that moment, which can
  differ from the e-ink while it is still catching up.
- While a message is shown, and until the first picture after it is
  painted, taps and swipes are not sent to the server. The Back arrow in a
  message's header still leaves.

### Messages

| Message | Meaning |
| --- | --- |
| No VNC settings… | The settings file or its `vnc` entry is missing |
| The VNC settings are invalid | The file is not valid JSON, `host` is missing, `port` is out of range, or `password_obf` is damaged |
| Cannot reach the VNC server. Still trying... | Three connection attempts failed |
| Connection lost. Reconnecting... | The connection dropped |
| This address is not a VNC server | Something other than VNC answered on that port |
| The VNC server refused the connection | The server refused the login, for example after too many failed attempts |
| The VNC server needs a password… | The server only accepts a password and the settings have none |
| The VNC server offers no login this device supports | Only login types other than "none" and "VNC password" are offered |
| The VNC server rejected the password | Wrong password |
| The VNC screen is too large… | The server screen is over 2048 pixels on a side or over 1,048,576 pixels in all |

### Limits

- Plain VNC on the local network: the screen and the password challenge cross
  the network unencrypted, and the VNC password scheme is weak. Do not expose
  the VNC port outside your network.
- The device asks for the Hextile and CopyRect encodings at 16 bits per pixel
  and also accepts Raw, which every VNC server can send.
