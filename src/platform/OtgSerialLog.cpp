#include "OtgSerialLog.h"

#if CROSSPOINT_OTG_SERIAL_LOG

#include <Arduino.h>
#include <HalStorage.h>
#include <Logging.h>
#include <USB.h>
#include <USBCDC.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <algorithm>
#include <cstring>
#include <optional>

extern "C" bool tud_disconnect(void);
extern "C" bool tud_cdc_n_connected(uint8_t itf);

namespace otg_serial_log {
namespace {

// Sized for a LOG_LEVEL 2 boot log. Static so capture works before any heap use;
// it exists only in CROSSPOINT_OTG_SERIAL_LOG builds. Must be a power of two so
// the uint32_t byte counter maps onto it across wraparound.
constexpr size_t HISTORY_BYTES = 8192;
static_assert((HISTORY_BYTES & (HISTORY_BYTES - 1)) == 0, "HISTORY_BYTES must be a power of two");
constexpr size_t CHUNK_BYTES = 64;  // one full-speed bulk packet
// Heap-allocated by xTaskCreate, only when the marker exists.
constexpr uint32_t DRAIN_STACK_BYTES = 3072;
constexpr TickType_t IDLE_POLL_TICKS = pdMS_TO_TICKS(10);
constexpr TickType_t CLOSED_POLL_TICKS = pdMS_TO_TICKS(50);

char history[HISTORY_BYTES];
uint32_t appendedBytes = 0;  // total ever appended; the history holds the last HISTORY_BYTES
portMUX_TYPE historyLock = portMUX_INITIALIZER_UNLOCKED;

// Constructing USBCDC registers its TinyUSB interface for good, so it is only
// emplaced when the port starts.
std::optional<USBCDC> cdc;
bool started = false;

// Runs on the logging task, so it only copies; the drain task does all USB I/O.
void appendHistory(const char* line, size_t len) {
  taskENTER_CRITICAL(&historyLock);
  while (len > 0) {
    const size_t offset = appendedBytes % HISTORY_BYTES;
    const size_t n = std::min(len, HISTORY_BYTES - offset);
    memcpy(history + offset, line, n);
    line += n;
    len -= n;
    appendedBytes += n;
  }
  taskEXIT_CRITICAL(&historyLock);
}

uint32_t oldestKeptByte() {
  taskENTER_CRITICAL(&historyLock);
  const uint32_t oldest = appendedBytes > HISTORY_BYTES ? appendedBytes - HISTORY_BYTES : 0;
  taskEXIT_CRITICAL(&historyLock);
  return oldest;
}

// Copies up to `max` bytes from `cursor`, first skipping bytes already overwritten.
size_t readHistory(uint32_t& cursor, char* out, size_t max) {
  taskENTER_CRITICAL(&historyLock);
  if (appendedBytes - cursor > HISTORY_BYTES) cursor = appendedBytes - HISTORY_BYTES;
  const size_t offset = cursor % HISTORY_BYTES;
  const size_t n = std::min({max, static_cast<size_t>(appendedBytes - cursor), HISTORY_BYTES - offset});
  memcpy(out, history + offset, n);
  taskEXIT_CRITICAL(&historyLock);
  return n;
}

// Sole writer to the port. Writes only what the TX FIFO can take, so it never
// waits inside USBCDC::write. When a terminal opens it sends the whole history.
void drainTask(void*) {
  uint32_t cursor = 0;
  bool hostOpen = false;
  char chunk[CHUNK_BYTES];
  for (;;) {
    // Host input is ignored; draining it keeps a full RX queue from stalling the USB task.
    while (cdc->read() >= 0) {
    }
    const bool open = tud_cdc_n_connected(0);
    if (open && !hostOpen) cursor = oldestKeptByte();
    hostOpen = open;
    if (!open) {
      vTaskDelay(CLOSED_POLL_TICKS);
      continue;
    }
    const int space = cdc->availableForWrite();
    const size_t n = space > 0 ? readHistory(cursor, chunk, std::min(static_cast<size_t>(space), CHUNK_BYTES)) : 0;
    if (n == 0) {
      vTaskDelay(space > 0 ? IDLE_POLL_TICKS : 1);
      continue;
    }
    const size_t written = cdc->write(reinterpret_cast<const uint8_t*>(chunk), n);
    cursor += written;
    if (written == 0) vTaskDelay(1);
  }
}

}  // namespace

void beginCapture() { setLogMirror(&appendHistory); }

bool begin(const bool allowed) {
  if (started) return true;
  if (!allowed || !Storage.exists(OTG_SERIAL_LOG_MARKER)) {
    setLogMirror(nullptr);
    return false;
  }

  cdc.emplace(0);
  // A 1200-baud touch would reboot into USB download mode, which locked units disable.
  cdc->enableReboot(false);
  cdc->setTxTimeoutMs(0);
  cdc->begin();
  // Before USB.begin(), so a failure here never leaves a port nothing writes to.
  if (xTaskCreate(drainTask, "otgLogDrain", DRAIN_STACK_BYTES, nullptr, tskIDLE_PRIORITY + 1, nullptr) != pdPASS) {
    LOG_ERR("OTGLOG", "Drain task needs %lu B stack", static_cast<unsigned long>(DRAIN_STACK_BYTES));
    setLogMirror(nullptr);
    return false;
  }
  if (!USB.begin()) {
    LOG_ERR("OTGLOG", "USB-OTG start failed");
    setLogMirror(nullptr);
    return false;
  }
  started = true;
  LOG_INF("OTGLOG", "Log on USB-OTG CDC; delete %s to disable", OTG_SERIAL_LOG_MARKER);
  return true;
}

void end() {
  if (started) tud_disconnect();
}

}  // namespace otg_serial_log

#endif
