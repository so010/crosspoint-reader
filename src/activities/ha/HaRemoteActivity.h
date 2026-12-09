#pragma once

#if CROSSPOINT_HA_DASHBOARD

#include <HalMemory.h>

#include <atomic>
#include <memory>
#include <string>

#include "activities/Activity.h"
#include "ha/HaConfig.h"
#include "ha/VncClient.h"

// HA Remote: the screen of a VNC server, such as Home Assistant's VNC Web
// Browser add-on, shown in black and white. A tap clicks the server screen at
// that point; an up or down swipe scrolls it.
// Joins Wi-Fi on entry; leaving turns Wi-Fi off and restarts to Home like
// other Wi-Fi screens.
class HaRemoteActivity final : public Activity {
 public:
  HaRemoteActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  bool preventAutoSleep() override;

 private:
  void connectWifi();
  void startClient();
  // Ends the session for good and turns Wi-Fi off.
  void stopClient();
  void pollClient();
  void handleTouch();
  void showMessage(const char* title, std::string detail = {});
  void showProblem();
  // Copies the client's screen for the render task and asks for a paint.
  void publishFrame();
  void renderFrame() const;
  void renderMessage() const;
  std::string serverText() const;

  ha::VncConfig config;
  std::unique_ptr<ha::VncClient> client;

  // Written under RenderLock by the main task, read by the render task.
  HalMemory::PsramBuffer shown;
  ha::vnc::ServerSize shownSize;
  bool frameMode = false;
  std::string messageTitle;
  std::string messageDetail;
  // The next paint is a half refresh: the screen changed between text and picture.
  bool cleanNextPaint = true;
  // Counts published pictures; the render task reports the last one it painted.
  uint32_t shownFrame = 0;
  std::atomic<uint32_t> paintedFrame{0};
  // Main task only: the first picture after a message. Touch waits until it is
  // painted, so a tap on the message is not sent to the server.
  uint32_t pictureStartFrame = 0;

  // A changed screen waits until it has been still for a moment, so an
  // animation does not repaint the e-ink every second.
  bool framePending = false;
  unsigned long pendingSinceMs = 0;
  unsigned long lastChangeMs = 0;
  bool shownReconnecting = false;
  bool unreachableShown = false;
  // Wi-Fi was joined in this visit; leaving then restarts even after the radio was turned off.
  bool wifiUsed = false;

  // Render task only: counts paints to insert a ghost-clearing refresh.
  uint8_t paintsSinceClean = 0;
};

#endif  // CROSSPOINT_HA_DASHBOARD
