#if CROSSPOINT_HA_DASHBOARD

#include "HaDashboardActivity.h"

#include <GfxRenderer.h>
#include <HalGPIO.h>
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>
#include <WiFi.h>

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
    "This dashboard is auto-generated. Put the URL path of one you created in the settings file.";
constexpr const char* TEXT_EMPTY = "This dashboard shows no entities";
constexpr const char* TEXT_TOO_LARGE = "Could not load the dashboard. It may be too large (over 15 KB).";
constexpr const char* TEXT_RECONNECTING = "Reconnecting...";
constexpr const char* TEXT_PREV_VIEW = "Prev view";
constexpr const char* TEXT_NEXT_VIEW = "Next view";

// Failed connection attempts before the screen says the server is unreachable.
constexpr uint8_t UNREACHABLE_AFTER = 3;
// Sensors can change every second; collect changes into one e-ink update.
constexpr unsigned long VALUE_PAINT_INTERVAL_MS = 5000;
// Every Nth paint is a half refresh, to clear the ghosting of fast updates.
constexpr uint8_t CLEAN_REFRESH_EVERY = 20;
}  // namespace

HaDashboardActivity::HaDashboardActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : UiListActivity("HaDashboard", renderer, mappedInput), header(TEXT_TITLE) {}

void HaDashboardActivity::onEnter() {
  UiListActivity::onEnter();
  ha::setDashboardOpen(true);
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
  ha::setDashboardOpen(false);
  UiListActivity::onExit();
  if (wifiUsed || WiFi.getMode() != WIFI_MODE_NULL) {
    WiFi.disconnect(false);
    delay(30);
    silentRestart();
  }
}

bool HaDashboardActivity::preventAutoSleep() { return client && gpio.isUsbConnected(); }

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
  if (!showingRows && !unreachableShown && client->connectFailures() >= UNREACHABLE_AFTER) {
    unreachableShown = true;
    showMessage(TEXT_UNREACHABLE, config.host + ":" + std::to_string(config.port));
  }
  const bool newLayout = client->takeLayoutChanged();
  if (client->takeValuesChanged()) valuesPending = true;
  const bool reconnecting = client->reconnecting();
  const bool becameLive = state == ha::LinkState::Live && !shownLive;
  shownLive = state == ha::LinkState::Live;
  const bool valuesDue = valuesPending && millis() - lastValuePaintMs >= VALUE_PAINT_INTERVAL_MS;
  if (newLayout || (showingRows && (becameLive || valuesDue || reconnecting != shownReconnecting))) {
    valuesPending = false;
    lastValuePaintMs = millis();
    publishRows(newLayout);
  }
  shownReconnecting = reconnecting;
}

bool HaDashboardActivity::handleCustomInput() {
  pollClient();
  const size_t viewCount = model.views().size();
  if (!showingRows || viewCount < 2) return false;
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
    showingRows = false;
    items.clear();
    rows.clear();
    header = TEXT_TITLE;
  }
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

void HaDashboardActivity::publishRows(const bool newLayout) {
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
    next.push_back(std::move(row));
  }
  std::string nextHeader = headerText();
  // Changes to entities on other views, or to values that format the same, need no e-ink update.
  if (!newLayout && showingRows && next == rows && nextHeader == header) return;

  {
    RenderLock lock;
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
    showingRows = true;
    if (newLayout) nav.requestSelection(0);
  }
  requestUpdate();
}

std::string HaDashboardActivity::headerText() const {
  if (client && client->reconnecting()) return TEXT_RECONNECTING;
  const std::vector<ha::HaView>& views = model.views();
  std::string title = views[view].title.empty() ? std::string(TEXT_TITLE) : views[view].title;
  if (views.size() > 1) title += " (" + std::to_string(view + 1) + "/" + std::to_string(views.size()) + ")";
  return title;
}

int HaDashboardActivity::listCount() const { return showingRows ? static_cast<int>(items.size()) : 0; }

void HaDashboardActivity::buildScreen(UiScreen& screen) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  screen.setContentMarginFromScreen(fui::Insets{static_cast<int16_t>(metrics.topPadding + metrics.headerHeight), 0,
                                                static_cast<int16_t>(metrics.buttonHintsHeight), 0});
  if (!showingRows) {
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
  const auto labels = mappedInput.mapLabels(tr(STR_BACK), "", multipleViews ? TEXT_PREV_VIEW : tr(STR_DIR_UP),
                                            multipleViews ? TEXT_NEXT_VIEW : tr(STR_DIR_DOWN));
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
