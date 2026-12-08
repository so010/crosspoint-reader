#if CROSSPOINT_HA_DASHBOARD

#include "HaDashboardPower.h"

#include <esp_attr.h>
#include <esp_system.h>

namespace ha {

namespace {
bool open = false;
// RTC memory survives deep sleep but not power loss.
RTC_DATA_ATTR bool sleptFromDashboard = false;
}  // namespace

void setDashboardOpen(const bool isOpen) { open = isOpen; }

void noteSleep() { sleptFromDashboard = open; }

bool sleepKeepsDashboard() { return sleptFromDashboard; }

bool takeWakeIntoDashboard() {
  const bool wake = sleptFromDashboard && esp_reset_reason() == ESP_RST_DEEPSLEEP;
  sleptFromDashboard = false;
  return wake;
}

}  // namespace ha

#endif  // CROSSPOINT_HA_DASHBOARD
