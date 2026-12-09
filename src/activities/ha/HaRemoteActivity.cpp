#if CROSSPOINT_HA_DASHBOARD

#include "HaRemoteActivity.h"

#include <GfxRenderer.h>
#include <HalGPIO.h>
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>
#include <WiFi.h>

#include <algorithm>
#include <cstring>

#include "MappedInputManager.h"
#include "SilentRestart.h"
#include "activities/network/WifiSelectionActivity.h"
#include "components/HeaderBackTapTarget.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "ha/HaDashboardPower.h"

namespace {
// English only, like the Home Assistant dashboard.
constexpr const char* TEXT_TITLE = "HA Remote";
constexpr const char* TEXT_NO_CONFIG = "No VNC settings. Add a \"vnc\" entry to the settings file.";
constexpr const char* TEXT_BAD_CONFIG = "The VNC settings are invalid";
constexpr const char* TEXT_UNREACHABLE = "Cannot reach the VNC server. Still trying...";
constexpr const char* TEXT_RECONNECTING = "Connection lost. Reconnecting...";
constexpr const char* TEXT_NOT_VNC = "This address is not a VNC server";
constexpr const char* TEXT_REFUSED = "The VNC server refused the connection";
constexpr const char* TEXT_NEEDS_PASSWORD = "The VNC server needs a password. Add it to the settings file.";
constexpr const char* TEXT_UNSUPPORTED = "The VNC server offers no login this device supports";
constexpr const char* TEXT_AUTH_FAILED = "The VNC server rejected the password";
constexpr const char* TEXT_TOO_LARGE =
    "The VNC screen is too large. Set it to the size of this screen, such as 480x800.";

// Failed connection attempts before the screen says the server is unreachable.
constexpr uint8_t UNREACHABLE_AFTER = 3;
// A changed screen is painted once it has been still this long...
constexpr unsigned long SETTLE_MS = 1500;
// ...or, while it keeps changing, this long after the first change.
constexpr unsigned long MAX_PAINT_DELAY_MS = 5000;
// While the result of a tap or scroll arrives, a change is painted once still
// for INPUT_SETTLE_MS, or INPUT_MAX_PAINT_DELAY_MS after the first change.
constexpr unsigned long INPUT_SETTLE_MS = 300;
constexpr unsigned long INPUT_MAX_PAINT_DELAY_MS = 1500;
// Wheel steps for one swipe: in the add-on's browser one step is 120 pixels,
// so a swipe moves the page 720 pixels.
constexpr int SWIPE_SCROLL_STEPS = 6;
static_assert(SWIPE_SCROLL_STEPS <= ha::VncClient::MAX_SCROLL_STEPS);
// Every Nth paint is a half refresh, to clear the ghosting of fast updates.
constexpr uint8_t CLEAN_REFRESH_EVERY = 20;
constexpr int MESSAGE_MAX_LINES = 4;
}  // namespace

HaRemoteActivity::HaRemoteActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : Activity("HaRemote", renderer, mappedInput) {}

void HaRemoteActivity::onEnter() {
  Activity::onEnter();
  ha::setOpenScreen(ha::Screen::Remote);
  switch (ha::loadVncConfig(config)) {
    case ha::ConfigStatus::Missing:
      showMessage(TEXT_NO_CONFIG, ha::CONFIG_FILE);
      return;
    case ha::ConfigStatus::Invalid:
    case ha::ConfigStatus::NotHttp:
      showMessage(TEXT_BAD_CONFIG, ha::CONFIG_FILE);
      return;
    case ha::ConfigStatus::Ok:
      break;
  }
  connectWifi();
}

void HaRemoteActivity::onExit() {
  client.reset();
  // ActivityManager calls onExit() while it holds the RenderLock.
  frameMode = false;
  shown.reset();
  ha::setOpenScreen(ha::Screen::None);
  Activity::onExit();
  if (wifiUsed || WiFi.getMode() != WIFI_MODE_NULL) {
    WiFi.disconnect(false);
    delay(30);
    silentRestart();
  }
}

bool HaRemoteActivity::preventAutoSleep() { return client && gpio.isUsbConnected(); }

void HaRemoteActivity::connectWifi() {
  if (WiFi.status() == WL_CONNECTED && WiFi.localIP() != IPAddress(0, 0, 0, 0)) {
    startClient();
    return;
  }
  auto wifi = makeUniqueNoThrow<WifiSelectionActivity>(renderer, mappedInput);
  if (!wifi) {
    LOG_ERR("VNC", "OOM: Wi-Fi selection");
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

void HaRemoteActivity::startClient() {
  wifiUsed = true;
  client = makeUniqueNoThrow<ha::VncClient>();
  if (!client) {
    LOG_ERR("VNC", "OOM: client");
    stopClient();
    showMessage(tr(STR_MEMORY_ERROR));
    return;
  }
  showMessage(tr(STR_CONNECTING), serverText());
  client->begin(config);
}

void HaRemoteActivity::loop() {
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    finish();
    return;
  }
  // Touch first: it was made on the picture shown before this pass.
  handleTouch();
  pollClient();
}

void HaRemoteActivity::handleTouch() {
  int x = 0;
  int y = 0;
  const bool tapped = mappedInput.wasScreenTapped(x, y);
  // Left and right swipes are not scrolls; the one from the left edge is Back.
  const MappedInputManager::SwipeDir swipe = tapped ? MappedInputManager::SwipeDir::None : mappedInput.wasSwipe(&x, &y);
  const bool scrollSwipe = swipe == MappedInputManager::SwipeDir::Up || swipe == MappedInputManager::SwipeDir::Down;
  if (!tapped && !scrollSwipe) return;
  // Touch acts only while the live picture is shown.
  if (!client || client->state() != ha::VncClient::State::Live || !frameMode) return;
  // A message may still be on the e-ink until the first picture after it is painted.
  if (paintedFrame.load() < pictureStartFrame) return;

  const int screenWidth = renderer.getScreenWidth();
  const int screenHeight = renderer.getScreenHeight();
  uint16_t serverX = 0;
  uint16_t serverY = 0;
  const bool onFrame = ha::vnc::displayToServer(screenWidth, screenHeight, shownSize, x, y, serverX, serverY);
  if (tapped) {
    if (!onFrame) return;
    client->click(serverX, serverY);
  } else {
    // Scroll what is under the finger; a swipe beside a small picture scrolls its middle.
    if (!onFrame) {
      serverX = shownSize.width / 2;
      serverY = shownSize.height / 2;
    }
    // A swipe up moves the page up, like the wheel turned down.
    const int steps = swipe == MappedInputManager::SwipeDir::Up ? SWIPE_SCROLL_STEPS : -SWIPE_SCROLL_STEPS;
    client->scroll(serverX, serverY, steps);
  }
}

void HaRemoteActivity::pollClient() {
  if (!client) return;
  client->loop();
  switch (client->state()) {
    case ha::VncClient::State::Stopped:
      showProblem();
      stopClient();
      return;
    case ha::VncClient::State::Connecting:
      framePending = false;
      if (client->reconnecting()) {
        if (!shownReconnecting) showMessage(TEXT_RECONNECTING, serverText());
        shownReconnecting = true;
      } else if (!unreachableShown && client->connectFailures() >= UNREACHABLE_AFTER) {
        unreachableShown = true;
        showMessage(TEXT_UNREACHABLE, serverText());
      }
      return;
    case ha::VncClient::State::Live:
      break;
  }
  shownReconnecting = false;
  const unsigned long now = millis();
  if (client->takeFrameChanged()) {
    if (!framePending) pendingSinceMs = now;
    framePending = true;
    lastChangeMs = now;
  }
  if (!framePending) return;
  const bool afterInput = client->followingInput();
  const unsigned long settleMs = afterInput ? INPUT_SETTLE_MS : SETTLE_MS;
  const unsigned long maxDelayMs = afterInput ? INPUT_MAX_PAINT_DELAY_MS : MAX_PAINT_DELAY_MS;
  // The first picture after a message is shown at once.
  if (!frameMode || now - lastChangeMs >= settleMs || now - pendingSinceMs >= maxDelayMs) publishFrame();
}

void HaRemoteActivity::publishFrame() {
  framePending = false;
  const ha::vnc::ServerSize size = client->frameSize();
  const size_t pixels = static_cast<size_t>(size.width) * size.height;
  // A new size (first picture, or the server changed it): allocate outside the lock.
  HalMemory::PsramBuffer resized;
  if (!shown || shownSize.width != size.width || shownSize.height != size.height) {
    {
      RenderLock lock;
      frameMode = false;
      shown.reset();
      shownSize = {};
    }
    resized = HalMemory::allocatePsram(pixels);
    if (!resized) {
      LOG_ERR("VNC", "OOM: shown screen (%u bytes)", static_cast<unsigned>(pixels));
      stopClient();
      showMessage(tr(STR_MEMORY_ERROR));
      return;
    }
  }
  {
    // While a paint runs, copy on a later pass instead of stalling the connection.
    RenderLock lock(resized ? RenderLock::Mode::Blocking : RenderLock::Mode::Try);
    if (!lock.ownsLock()) {
      framePending = true;
      return;
    }
    if (resized) {
      shown = std::move(resized);
      shownSize = size;
    }
    memcpy(shown.get(), client->frame(), pixels);
    ++shownFrame;
    if (!frameMode) {
      cleanNextPaint = true;
      pictureStartFrame = shownFrame;
    }
    frameMode = true;
  }
  requestUpdate();
}

void HaRemoteActivity::stopClient() {
  client.reset();
  // Nothing will retry: release the radio.
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);
}

void HaRemoteActivity::showMessage(const char* title, std::string detail) {
  {
    RenderLock lock;
    messageTitle = title;
    messageDetail = std::move(detail);
    if (frameMode) cleanNextPaint = true;
    frameMode = false;
  }
  requestUpdate();
}

void HaRemoteActivity::showProblem() {
  switch (client->problem()) {
    case ha::VncClient::Problem::NotVnc:
      showMessage(TEXT_NOT_VNC, serverText());
      break;
    case ha::VncClient::Problem::Refused:
      showMessage(TEXT_REFUSED, serverText());
      break;
    case ha::VncClient::Problem::NeedsPassword:
      showMessage(TEXT_NEEDS_PASSWORD, ha::CONFIG_FILE);
      break;
    case ha::VncClient::Problem::Unsupported:
      showMessage(TEXT_UNSUPPORTED, serverText());
      break;
    case ha::VncClient::Problem::AuthFailed:
      showMessage(TEXT_AUTH_FAILED, ha::CONFIG_FILE);
      break;
    case ha::VncClient::Problem::TooLarge:
      showMessage(TEXT_TOO_LARGE);
      break;
    case ha::VncClient::Problem::NoMemory:
    case ha::VncClient::Problem::None:
      showMessage(tr(STR_MEMORY_ERROR));
      break;
  }
}

std::string HaRemoteActivity::serverText() const { return config.host + ":" + std::to_string(config.port); }

void HaRemoteActivity::render(RenderLock&&) {
  const uint32_t frame = frameMode ? shownFrame : 0;
  renderer.clearScreen();
  if (frameMode) {
    renderFrame();
  } else {
    renderMessage();
  }
  const bool clean = cleanNextPaint || ++paintsSinceClean >= CLEAN_REFRESH_EVERY;
  if (clean) {
    paintsSinceClean = 0;
    cleanNextPaint = false;
  }
  renderer.displayBuffer(clean ? HalDisplay::HALF_REFRESH : HalDisplay::FAST_REFRESH);
  if (frame != 0) paintedFrame.store(frame);
}

void HaRemoteActivity::renderFrame() const {
  // No header here: a tap where an earlier message's Back button was must not leave.
  HeaderBackTapTarget::clear();
  const int screenWidth = renderer.getScreenWidth();
  const int screenHeight = renderer.getScreenHeight();
  const int frameWidth = shownSize.width;
  const ha::vnc::Placement at = ha::vnc::placeFrame(screenWidth, screenHeight, shownSize);
  const int visibleWidth = std::min(frameWidth, screenWidth - at.left);
  const int visibleHeight = std::min(static_cast<int>(shownSize.height), screenHeight - at.top);
  for (int y = 0; y < visibleHeight; ++y) {
    const uint8_t* row = shown.get() + static_cast<size_t>(y) * frameWidth;
    for (int x = 0; x < visibleWidth; ++x) {
      if (ha::vnc::inkIsBlack(row[x], x, y)) renderer.drawPixel(at.left + x, at.top + y, true);
    }
  }
}

void HaRemoteActivity::renderMessage() const {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int screenWidth = renderer.getScreenWidth();
  const int screenHeight = renderer.getScreenHeight();
  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, screenWidth, metrics.headerHeight}, TEXT_TITLE);

  const int textWidth = screenWidth - 2 * metrics.contentSidePadding;
  const std::vector<std::string> titleLines =
      renderer.wrappedText(UI_10_FONT_ID, messageTitle.c_str(), textWidth, MESSAGE_MAX_LINES, EpdFontFamily::BOLD);
  const std::vector<std::string> detailLines =
      messageDetail.empty() ? std::vector<std::string>{}
                            : renderer.wrappedText(UI_10_FONT_ID, messageDetail.c_str(), textWidth, MESSAGE_MAX_LINES);
  const int lineHeight = renderer.getLineHeight(UI_10_FONT_ID);
  const int gap = detailLines.empty() ? 0 : lineHeight / 2;
  const int blockHeight = static_cast<int>(titleLines.size() + detailLines.size()) * lineHeight + gap;
  int y = (screenHeight - blockHeight) / 2;
  for (const std::string& line : titleLines) {
    renderer.drawCenteredText(UI_10_FONT_ID, y, line.c_str(), true, EpdFontFamily::BOLD);
    y += lineHeight;
  }
  y += gap;
  for (const std::string& line : detailLines) {
    renderer.drawCenteredText(UI_10_FONT_ID, y, line.c_str());
    y += lineHeight;
  }

  const auto labels = mappedInput.mapLabels(tr(STR_BACK), "", "", "");
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
}

#endif  // CROSSPOINT_HA_DASHBOARD
