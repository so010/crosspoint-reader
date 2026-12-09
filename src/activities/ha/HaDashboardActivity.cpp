#if CROSSPOINT_HA_DASHBOARD

#include "HaDashboardActivity.h"

#include <GfxRenderer.h>
#include <HalGPIO.h>
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>
#include <WiFi.h>

#include <algorithm>

#include "MappedInputManager.h"
#include "SilentRestart.h"
#include "activities/network/WifiSelectionActivity.h"
#include "components/CatalogScreens.h"
#include "components/UITheme.h"
#include "ha/HaDashboardPower.h"

namespace fui = freeink::ui;

namespace {
// English only: this fork-only screen adds no I18n keys, so builds without
// CROSSPOINT_HA_DASHBOARD carry none of its text.
constexpr const char* TEXT_TITLE = "Home Assistant";
constexpr const char* TEXT_NO_CONFIG = "No Home Assistant settings file";
constexpr const char* TEXT_BAD_CONFIG = "Home Assistant settings are invalid";
constexpr const char* TEXT_HTTP_ONLY = "Only http:// addresses are supported";
constexpr const char* TEXT_UNREACHABLE = "Cannot reach Home Assistant. Still trying...";
constexpr const char* TEXT_AUTH_FAILED = "Home Assistant rejected the token";
constexpr const char* TEXT_NOT_FOUND = "Dashboard not found";
constexpr const char* TEXT_AUTO =
    "Home Assistant generates this dashboard. Use one you built, or take control of this one in Home Assistant.";
constexpr const char* TEXT_EMPTY = "This dashboard shows no entities";
constexpr const char* TEXT_TOO_LARGE = "Could not load the dashboard. It may be too large (over 15 KB).";
constexpr const char* TEXT_RECONNECTING = "Reconnecting...";
constexpr const char* TEXT_PREV_VIEW = "Prev view";
constexpr const char* TEXT_NEXT_VIEW = "Next view";
constexpr const char* TEXT_NOT_CONNECTED = "Not connected";
constexpr const char* TEXT_FAILED = "Failed: ";
constexpr const char* TEXT_NOT_SENT = "not sent";
constexpr const char* TEXT_BUSY = "Busy, try again";

// Failed connection attempts before the screen says the server is unreachable.
constexpr uint8_t UNREACHABLE_AFTER = 3;
// Sensors can change every second; collect changes into one e-ink update.
constexpr unsigned long VALUE_PAINT_INTERVAL_MS = 5000;
// Every Nth paint is a half refresh, to clear the ghosting of fast updates.
constexpr uint8_t CLEAN_REFRESH_EVERY = 20;
// How long an action's result stays in the header.
constexpr unsigned long STATUS_MS = 4000;
// How long after a toggle or choice its row is watched to paint the change at
// once; matches the client's 10 s wait for a reply.
constexpr unsigned long FLUSH_WINDOW_MS = 10000;
}  // namespace

HaDashboardActivity::HaDashboardActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : UiListActivity("HaDashboard", renderer, mappedInput), header(TEXT_TITLE) {}

void HaDashboardActivity::onEnter() {
  UiListActivity::onEnter();
  ha::setOpenScreen(ha::Screen::Dashboard);
  switch (ha::loadConfig(config)) {
    case ha::ConfigStatus::Missing:
      showMessage(TEXT_NO_CONFIG, ha::CONFIG_FILE);
      return;
    case ha::ConfigStatus::Invalid:
      showMessage(TEXT_BAD_CONFIG, ha::CONFIG_FILE);
      return;
    case ha::ConfigStatus::NotHttp:
      showMessage(TEXT_HTTP_ONLY, ha::CONFIG_FILE);
      return;
    case ha::ConfigStatus::Ok:
      break;
  }
  connectWifi();
}

void HaDashboardActivity::onExit() {
  client.reset();
  ha::setOpenScreen(ha::Screen::None);
  UiListActivity::onExit();
  if (wifiUsed || WiFi.getMode() != WIFI_MODE_NULL) {
    WiFi.disconnect(false);
    delay(30);
    silentRestart();
  }
}

bool HaDashboardActivity::preventAutoSleep() { return client && gpio.isUsbConnected(); }

// The socket takes one message per loop pass, and loading is two per entity:
// no idle delay until it is done.
bool HaDashboardActivity::skipLoopDelay() { return client && client->state() == ha::LinkState::Loading; }

void HaDashboardActivity::connectWifi() {
  if (WiFi.status() == WL_CONNECTED && WiFi.localIP() != IPAddress(0, 0, 0, 0)) {
    startClient();
    return;
  }
  auto wifi = makeUniqueNoThrow<WifiSelectionActivity>(renderer, mappedInput);
  if (!wifi) {
    LOG_ERR("HA", "OOM: Wi-Fi selection");
    showMessage(tr(STR_MEMORY_ERROR));
    return;
  }
  showMessage(tr(STR_CONNECTING));
  startActivityForResult(std::move(wifi), [this](const ActivityResult& result) {
    if (result.isCancelled) {
      showMessage(tr(STR_WIFI_CONN_FAILED));
    } else {
      startClient();
    }
  });
}

void HaDashboardActivity::startClient() {
  wifiUsed = true;
  client = makeUniqueNoThrow<ha::HaClient>(model);
  if (!client) {
    LOG_ERR("HA", "OOM: client");
    showMessage(tr(STR_MEMORY_ERROR));
    return;
  }
  showMessage(tr(STR_CONNECTING));
  client->begin(config);
}

void HaDashboardActivity::pollClient() {
  if (!client) return;
  client->loop();
  const ha::LinkState state = client->state();
  if (state == ha::LinkState::AuthFailed || state == ha::LinkState::DashboardError) {
    showProblem();
    client.reset();
    // Nothing will retry: release the radio.
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
    return;
  }
  if (mode == Mode::Message && !unreachableShown && client->connectFailures() >= UNREACHABLE_AFTER) {
    unreachableShown = true;
    showMessage(TEXT_UNREACHABLE, config.host + ":" + std::to_string(config.port));
  }
  const bool newLayout = client->takeLayoutChanged();
  // The watched row's position means nothing in a reloaded dashboard.
  if (newLayout) flushRow = -1;
  if (client->takeValuesChanged()) valuesPending = true;
  switch (client->takeCallOutcome()) {
    case ha::CallOutcome::Done:
      if (announceDone) setStatus(tr(STR_DONE));
      break;
    case ha::CallOutcome::Failed:
      flushRow = -1;
      setStatus(std::string(TEXT_FAILED) + client->callError());
      break;
    case ha::CallOutcome::None:
      break;
  }
  // A status waits while the choice list shows; closing it restarts the time.
  const bool statusExpired = mode != Mode::Picker && !statusText.empty() && millis() - statusSinceMs >= STATUS_MS;
  if (statusExpired) statusText.clear();
  if (flushRow >= 0 && millis() - flushSinceMs >= FLUSH_WINDOW_MS) flushRow = -1;
  const bool reconnecting = client->reconnecting();
  const bool becameLive = state == ha::LinkState::Live && !shownLive;
  shownLive = state == ha::LinkState::Live;
  const bool valuesDue = valuesPending && (actedRowChanged() || millis() - lastValuePaintMs >= VALUE_PAINT_INTERVAL_MS);
  if (newLayout ||
      (mode != Mode::Message && (becameLive || valuesDue || statusExpired || reconnecting != shownReconnecting))) {
    valuesPending = false;
    lastValuePaintMs = millis();
    publishRows(newLayout);
  }
  shownReconnecting = reconnecting;
}

bool HaDashboardActivity::actedRowChanged() const {
  if (flushRow < 0) return false;
  const std::vector<ha::HaView>& views = model.views();
  if (view >= views.size() || flushBefore.modelRow >= views[view].rows.size()) return false;
  bool on = false;
  const bool isSwitch = model.rowSwitch(view, flushBefore.modelRow, on);
  return isSwitch != flushBefore.isSwitch || on != flushBefore.on ||
         model.rowValue(view, flushBefore.modelRow) != flushBefore.value;
}

bool HaDashboardActivity::handleCustomInput() {
  pollClient();
  const size_t viewCount = model.views().size();
  // In the choice list, Left/Right move the selection like on any list.
  if (mode != Mode::Rows || viewCount < 2) return false;
  const bool next = mappedInput.wasPressed(MappedInputManager::Button::Right);
  if (next || mappedInput.wasPressed(MappedInputManager::Button::Left)) {
    view = (view + (next ? 1 : viewCount - 1)) % viewCount;
    publishRows(true);
    return true;
  }
  // Left/Right only switch views: a held key must not page through the rows.
  return mappedInput.isPressed(MappedInputManager::Button::Left) ||
         mappedInput.isPressed(MappedInputManager::Button::Right);
}

void HaDashboardActivity::showMessage(const char* title, std::string detail) {
  {
    RenderLock lock;
    messageTitle = title;
    messageDetail = std::move(detail);
    mode = Mode::Message;
    items.clear();
    rows.clear();
    std::vector<ha::HaChoice>().swap(pickerChoices);
    header = TEXT_TITLE;
  }
  flushRow = -1;
  requestUpdate();
}

void HaDashboardActivity::showProblem() {
  if (client->state() == ha::LinkState::AuthFailed) {
    showMessage(TEXT_AUTH_FAILED, ha::CONFIG_FILE);
    return;
  }
  switch (client->problem()) {
    case ha::DashboardProblem::NotFound:
      showMessage(TEXT_NOT_FOUND, config.dashboard.empty() ? client->problemDetail()
                                                           : config.dashboard + ": " + client->problemDetail());
      break;
    case ha::DashboardProblem::AutoGenerated:
      showMessage(TEXT_AUTO, ha::CONFIG_FILE);
      break;
    case ha::DashboardProblem::TooLarge:
      showMessage(TEXT_TOO_LARGE);
      break;
    case ha::DashboardProblem::NoEntities:
    case ha::DashboardProblem::None:
      showMessage(TEXT_EMPTY);
      break;
  }
}

void HaDashboardActivity::publishRows(const bool newLayout, const bool force) {
  // Rows wait while the choice list shows; closing it publishes them.
  if (mode == Mode::Picker && !newLayout && !force) return;
  const std::vector<ha::HaView>& views = model.views();
  if (views.empty()) return;
  if (view >= views.size()) view = 0;

  std::vector<RowText> next;
  next.reserve(views[view].rows.size());
  std::string heading;
  for (size_t i = 0; i < views[view].rows.size(); ++i) {
    if (views[view].rows[i].entityId.empty()) {
      heading = model.rowLabel(view, i);
      continue;
    }
    RowText row;
    row.heading = std::move(heading);
    heading.clear();
    row.label = model.rowLabel(view, i);
    row.value = model.rowValue(view, i);
    row.isSwitch = model.rowSwitch(view, i, row.on);
    row.modelRow = i;
    row.action = model.rowAction(view, i);
    next.push_back(std::move(row));
  }
  if (newLayout || actedRowChanged()) flushRow = -1;
  std::string nextHeader = headerText();
  // Changes to entities on other views, or to values that format the same, need no e-ink update.
  if (!newLayout && !force && mode == Mode::Rows && next == rows && nextHeader == header) return;

  {
    RenderLock lock;
    const bool fromPicker = mode == Mode::Picker;
    rows = std::move(next);
    items.assign(rows.size(), fui::ListItem{});
    for (size_t i = 0; i < rows.size(); ++i) {
      fui::ListItem& item = items[i];
      item.label = rows[i].label.c_str();
      item.sectionHeading = rows[i].heading.empty() ? nullptr : rows[i].heading.c_str();
      item.toggle = rows[i].isSwitch;
      item.toggleChecked = rows[i].on;
      item.value = rows[i].isSwitch ? nullptr : rows[i].value.c_str();
      item.actionValue = static_cast<int16_t>(i);
    }
    header = std::move(nextHeader);
    multipleViews = views.size() > 1;
    mode = Mode::Rows;
    if (fromPicker) {
      // A tap that opened or chose in the choice list must not flash a row.
      app.clearTapFlash();
      std::vector<ha::HaChoice>().swap(pickerChoices);
    }
    if (newLayout) nav.requestSelection(0);
  }
  requestUpdate();
}

void HaDashboardActivity::activateIndex(const int index) {
  if (index < 0) return;
  switch (mode) {
    case Mode::Picker:
      pickChoice(static_cast<size_t>(index));
      break;
    case Mode::Rows:
      if (static_cast<size_t>(index) < rows.size()) runAction(static_cast<size_t>(index));
      break;
    case Mode::Message:
      break;
  }
}

void HaDashboardActivity::onBackButton() {
  if (mode == Mode::Picker) {
    closePicker();
  } else {
    finish();
  }
}

void HaDashboardActivity::runAction(const size_t listIndex) {
  const size_t modelRow = rows[listIndex].modelRow;
  const bool shownOn = rows[listIndex].on;
  const ha::RowAction action = model.rowAction(view, modelRow);
  // Act only as the screen shows: a row whose kind changed since the last paint waits for the next one.
  if (action == ha::RowAction::None || action != rows[listIndex].action) return;
  if (!client || client->state() != ha::LinkState::Live) {
    setStatus(TEXT_NOT_CONNECTED);
    return;
  }
  if (action == ha::RowAction::Choose) {
    openPicker(listIndex);
    return;
  }
  ha::HaServiceCall call;
  if (!model.rowCall(view, modelRow, shownOn, call)) return;
  sendCall(call, action == ha::RowAction::Press, action == ha::RowAction::Toggle ? static_cast<int>(listIndex) : -1);
}

void HaDashboardActivity::openPicker(const size_t listIndex) {
  const size_t modelRow = rows[listIndex].modelRow;
  std::vector<ha::HaChoice> choices = model.rowChoices(view, modelRow);
  if (choices.empty() || !model.rowCall(view, modelRow, false, pickerCall)) return;
  pickerReturnRow = listIndex;
  {
    RenderLock lock;
    pickerChoices = std::move(choices);
    items.assign(pickerChoices.size(), fui::ListItem{});
    int markedIndex = -1;
    for (size_t i = 0; i < pickerChoices.size(); ++i) {
      items[i].label = pickerChoices[i].label.c_str();
      items[i].sectionHeading = pickerChoices[i].heading;
      items[i].actionValue = static_cast<int16_t>(i);
      items[i].bold = pickerChoices[i].marked;
      if (items[i].bold && markedIndex < 0) markedIndex = static_cast<int>(i);
    }
    header = rows[listIndex].label;
    mode = Mode::Picker;
    app.clearTapFlash();
    nav.requestSelection(std::max(markedIndex, 0));
  }
  requestUpdate();
}

void HaDashboardActivity::closePicker() {
  // A status that arrived while the list showed gets its full time on the rows.
  if (!statusText.empty()) statusSinceMs = millis();
  publishRows(false, true);
  RenderLock lock;
  nav.requestSelection(static_cast<int>(pickerReturnRow));
}

void HaDashboardActivity::pickChoice(const size_t index) {
  if (index >= pickerChoices.size()) return;
  const ha::HaChoice choice = pickerChoices[index];
  ha::HaServiceCall call = pickerCall;
  ha::setChoice(call, choice);
  closePicker();
  if (pickerReturnRow >= rows.size()) return;
  // Choosing what the entity is set to now changes nothing.
  if (model.choiceIsCurrent(view, rows[pickerReturnRow].modelRow, choice)) return;
  if (!client || client->state() != ha::LinkState::Live) {
    setStatus(TEXT_NOT_CONNECTED);
    return;
  }
  // "Done" too: a preset, for one, does not change the row.
  sendCall(call, true, static_cast<int>(pickerReturnRow));
}

void HaDashboardActivity::sendCall(const ha::HaServiceCall& call, const bool announce, const int flushListRow) {
  // One call at a time; nothing is queued.
  if (client->callPending()) {
    setStatus(TEXT_BUSY);
    return;
  }
  if (!client->callService(call)) {
    setStatus(std::string(TEXT_FAILED) + TEXT_NOT_SENT);
    return;
  }
  announceDone = announce;
  if (flushListRow >= 0 && static_cast<size_t>(flushListRow) < rows.size()) {
    flushRow = flushListRow;
    flushBefore = rows[flushListRow];
    flushSinceMs = millis();
  } else {
    flushRow = -1;
  }
}

void HaDashboardActivity::setStatus(std::string text) {
  statusText = std::move(text);
  statusSinceMs = millis();
  if (mode == Mode::Rows) publishRows(false);
}

std::string HaDashboardActivity::headerText() const {
  // An action's result outranks "Reconnecting...", which it often explains.
  if (!statusText.empty()) return statusText;
  if (client && client->reconnecting()) return TEXT_RECONNECTING;
  const std::vector<ha::HaView>& views = model.views();
  std::string title = views[view].title.empty() ? std::string(TEXT_TITLE) : views[view].title;
  if (views.size() > 1) title += " (" + std::to_string(view + 1) + "/" + std::to_string(views.size()) + ")";
  return title;
}

int HaDashboardActivity::listCount() const { return mode == Mode::Message ? 0 : static_cast<int>(items.size()); }

void HaDashboardActivity::buildScreen(UiScreen& screen) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  screen.setContentMarginFromScreen(fui::Insets{static_cast<int16_t>(metrics.topPadding + metrics.headerHeight), 0,
                                                static_cast<int16_t>(metrics.buttonHintsHeight), 0});
  if (mode == Mode::Message) {
    if (messageDetail.empty()) {
      catalogCenteredBlock(screen, {{messageTitle.c_str(), true}});
    } else {
      catalogCenteredBlock(screen, {{messageTitle.c_str(), true}, {messageDetail.c_str()}});
    }
    return;
  }
  screen.spacer(static_cast<int16_t>(metrics.verticalSpacing));
  fui::ListProps props;
  props.items = items.data();
  props.count = static_cast<uint16_t>(items.size());
  props.action = ACTION_ROW;
  props.inputMask = fui::InputTouch;  // physical buttons stay in loop()
  syncListViewport(screen, props);
  screen.list(props);
}

void HaDashboardActivity::drawFooter() {
  bool canConfirm = false;
  switch (mode) {
    case Mode::Picker:
      canConfirm = true;
      break;
    case Mode::Rows: {
      const int selected = nav.selected;
      canConfirm =
          selected >= 0 && static_cast<size_t>(selected) < rows.size() && rows[selected].action != ha::RowAction::None;
      break;
    }
    case Mode::Message:
      break;
  }
  const bool viewKeys = multipleViews && mode == Mode::Rows;
  const auto labels =
      mappedInput.mapLabels(tr(STR_BACK), canConfirm ? tr(STR_SELECT) : "", viewKeys ? TEXT_PREV_VIEW : tr(STR_DIR_UP),
                            viewKeys ? TEXT_NEXT_VIEW : tr(STR_DIR_DOWN));
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
}

void HaDashboardActivity::render(RenderLock&&) {
  // UiListActivity::render with a periodic clean refresh.
  renderer.clearScreen();
  drawChrome();
  renderUi();
  for (int pass = 0; activeNav().consumeRebuildNeeded() && pass < 8; ++pass) {
    renderer.clearScreen();
    drawChrome();
    renderUi();
  }
  drawFooter();
  const bool clean = ++paintsSinceClean >= CLEAN_REFRESH_EVERY;
  if (clean) paintsSinceClean = 0;
  renderer.displayBuffer(clean ? HalDisplay::HALF_REFRESH : HalDisplay::FAST_REFRESH);
}

#endif  // CROSSPOINT_HA_DASHBOARD
