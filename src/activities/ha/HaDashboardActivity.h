#pragma once

#if CROSSPOINT_HA_DASHBOARD

#include <memory>
#include <string>
#include <vector>

#include "activities/UiListActivity.h"
#include "ha/HaClient.h"
#include "ha/HaConfig.h"
#include "ha/HaDashboardModel.h"

// Live, read-only list of a Home Assistant Lovelace dashboard: one page per
// view, one row per entity, card headings as section headings. Joins Wi-Fi on
// entry; leaving turns Wi-Fi off and restarts to Home like other Wi-Fi screens.
class HaDashboardActivity final : public UiListActivity {
 public:
  HaDashboardActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);

  void onEnter() override;
  void onExit() override;
  void render(RenderLock&&) override;
  bool preventAutoSleep() override;

 private:
  // Render-side copy of one entity row. heading is the card heading shown above it.
  struct RowText {
    std::string heading;
    std::string label;
    std::string value;
    bool isSwitch = false;
    bool on = false;
    bool operator==(const RowText&) const = default;
  };

  int listCount() const override;
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int) override {}
  bool handleCustomInput() override;
  const char* headerTitle() const override { return header.c_str(); }
  void drawFooter() override;

  void connectWifi();
  void startClient();
  void pollClient();
  void showMessage(const char* title, std::string detail = {});
  void showProblem();
  // Copies the current view out of the model for the render task.
  void publishRows(bool newLayout);
  std::string headerText() const;

  ha::HaConfig config;
  ha::HaDashboardModel model;
  std::unique_ptr<ha::HaClient> client;

  // Written under RenderLock by the main task, read by the render task.
  std::vector<RowText> rows;
  std::vector<freeink::ui::ListItem> items;
  std::string header;
  std::string messageTitle;
  std::string messageDetail;
  bool showingRows = false;
  bool multipleViews = false;

  size_t view = 0;
  bool valuesPending = false;
  bool shownReconnecting = false;
  bool shownLive = false;
  bool unreachableShown = false;
  // Wi-Fi was joined in this visit; leaving then restarts even after the radio was turned off.
  bool wifiUsed = false;
  unsigned long lastValuePaintMs = 0;
  // Render task only: counts paints to insert a ghost-clearing refresh.
  uint8_t paintsSinceClean = 0;
};

#endif  // CROSSPOINT_HA_DASHBOARD
