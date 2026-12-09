#if CROSSPOINT_HA_DASHBOARD

#include "HaDashboardPower.h"

#include <esp_attr.h>
#include <esp_system.h>

namespace ha {

namespace {
Screen open = Screen::None;
// RTC memory survives deep sleep but not power loss.
RTC_DATA_ATTR Screen sleptFrom = Screen::None;
}  // namespace

void setOpenScreen(const Screen screen) { open = screen; }

void noteSleep() { sleptFrom = open; }

bool sleepKeepsScreen() { return sleptFrom != Screen::None; }

Screen takeWakeScreen() {
  const Screen screen = esp_reset_reason() == ESP_RST_DEEPSLEEP ? sleptFrom : Screen::None;
  sleptFrom = Screen::None;
  return screen;
}

}  // namespace ha

#endif  // CROSSPOINT_HA_DASHBOARD
