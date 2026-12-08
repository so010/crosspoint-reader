#pragma once

#if CROSSPOINT_HA_DASHBOARD

#include <memory>
#include <string>
#include <vector>

#include "activities/UiListActivity.h"
#include "ha/HaClient.h"
#include "ha/HaConfig.h"
#include "ha/HaDashboardModel.h"

// Live list of a Home Assistant Lovelace dashboard: one page per view, one row
// per entity, card headings as section headings. Confirm toggles switches,
// runs scripts, scenes and buttons, and opens a list of choices for selects,
// dimmable lights, covers and climate entities.
// Joins Wi-Fi on entry; leaving turns Wi-Fi off and restarts to Home like
// other Wi-Fi screens.
class HaDashboardActivity final : public UiListActivity {
 public:
  HaDashboardActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);

  void onEnter() override;
  void onExit() override;
  void render(RenderLock&&) override;
  bool preventAutoSleep() override;
  bool skipLoopDelay() override;

 private:
  enum class Mode : uint8_t {
    Message,  // a centered message, no list
    Rows,     // the current view's entity rows
    // A Choose row's choices replace the rows. This is part of this screen,
    // not a child activity, so the connection keeps being served while it shows.
    Picker,
  };

  // Render-side copy of one entity row. heading is the card heading shown above it.
  struct RowText {
    std::string heading;
    std::string label;
    std::string value;
    // Index of the row in the model's view.
    size_t modelRow = 0;
    ha::RowAction action = ha::RowAction::None;
    bool isSwitch = false;
    bool on = false;
    bool operator==(const RowText&) const = default;
  };

  int listCount() const override;
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int index) override;
  bool handleCustomInput() override;
  void onBackButton() override;
  const char* headerTitle() const override { return header.c_str(); }
  void drawFooter() override;

  void connectWifi();
  void startClient();
  void pollClient();
  void showMessage(const char* title, std::string detail = {});
  void showProblem();
  // Copies the current view out of the model for the render task. force
  // repaints even when nothing changed, to restore the rows after the picker.
  void publishRows(bool newLayout, bool force = false);
  std::string headerText() const;

  void runAction(size_t listIndex);
  void openPicker(size_t listIndex);
  void closePicker();
  void pickChoice(size_t index);
  // announce: show "Done" when it succeeds. flushListRow: the list row whose
  // change is painted at once, or -1 for none.
  void sendCall(const ha::HaServiceCall& call, bool announce, int flushListRow);
  void setStatus(std::string text);
  // The row of the last toggle or choice no longer looks as it did when sent.
  bool actedRowChanged() const;

  ha::HaConfig config;
  ha::HaDashboardModel model;
  std::unique_ptr<ha::HaClient> client;

  // Written under RenderLock by the main task, read by the render task.
  std::vector<RowText> rows;
  std::vector<freeink::ui::ListItem> items;
  std::string header;
  std::string messageTitle;
  std::string messageDetail;
  Mode mode = Mode::Message;
  bool multipleViews = false;
  // The Picker rows, as the model listed them on opening; emptied when it closes.
  std::vector<ha::HaChoice> pickerChoices;

  size_t view = 0;
  bool valuesPending = false;
  bool shownReconnecting = false;
  bool shownLive = false;
  bool unreachableShown = false;
  // Wi-Fi was joined in this visit; leaving then restarts even after the radio was turned off.
  bool wifiUsed = false;
  unsigned long lastValuePaintMs = 0;

  // The entity the picker is for, without the choice.
  ha::HaServiceCall pickerCall;
  size_t pickerReturnRow = 0;

  // Short result of an action, shown in the header for a few seconds.
  std::string statusText;
  unsigned long statusSinceMs = 0;
  // After a toggle or choice, a change of that row is painted at once rather
  // than within 5 s, so the action does not look ignored.
  int flushRow = -1;
  RowText flushBefore;
  unsigned long flushSinceMs = 0;
  // The pending call is a press or a choice: say "Done" when it succeeds.
  bool announceDone = false;

  // Render task only: counts paints to insert a ghost-clearing refresh.
  uint8_t paintsSinceClean = 0;
};

#endif  // CROSSPOINT_HA_DASHBOARD
