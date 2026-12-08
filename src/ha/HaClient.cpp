#if CROSSPOINT_HA_DASHBOARD

#include "HaClient.h"

#include <HalMemory.h>
#include <Logging.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <algorithm>
#include <cstring>

namespace ha {

namespace {

constexpr const char* API_PATH = "/api/websocket";
constexpr uint32_t FIRST_RETRY_MS = 2000;
constexpr uint32_t MAX_RETRY_MS = 60000;
constexpr uint32_t PING_INTERVAL_MS = 15000;
constexpr uint32_t PONG_TIMEOUT_MS = 5000;
constexpr uint8_t MISSED_PONGS = 2;
// A subscription's first state message holds all its entities and must fit the
// library's 15 KB limit. One light with an effect list can send 3 KB, so each
// entity gets its own subscription.
constexpr size_t SUBSCRIBE_BATCH = 1;
constexpr uint8_t MAX_LOADING_DROPS = 2;
// Lovelace nests views, sections, grids and stacks.
constexpr uint8_t MAX_JSON_NESTING = 24;
// Home Assistant answers a service call when the service returns, which is
// at once for most; a slow integration can take a few seconds.
constexpr unsigned long CALL_TIMEOUT_MS = 10000;

}  // namespace

void HaClient::begin(const HaConfig& config) {
  token = config.token;
  dashboard = config.dashboard;
  stopped = false;
  retryDelayMs = FIRST_RETRY_MS;
  socket.onEvent([this](WStype_t type, uint8_t* payload, size_t length) { onSocketEvent(type, payload, length); });
  socket.setReconnectInterval(retryDelayMs);
  socket.enableHeartbeat(PING_INTERVAL_MS, PONG_TIMEOUT_MS, MISSED_PONGS);
  // No subprotocol: Home Assistant does not use one.
  socket.begin(config.host.c_str(), config.port, API_PATH, "");
  LOG_INF("HA", "Connecting to %s:%u", config.host.c_str(), config.port);
}

void HaClient::end() {
  if (stopped) return;
  stopped = true;
  socket.disconnect();
}

void HaClient::loop() {
  if (stopped) return;
  socket.loop();
  // Not from inside socket.loop(): the library is still using the connection there.
  if (subscribeFailed) socket.disconnect();
  if (pendingCallId != 0 && millis() - callSentMs >= CALL_TIMEOUT_MS) finishCall(false, "no reply");
}

bool HaClient::callService(const HaServiceCall& call) {
  if (linkState != LinkState::Live || pendingCallId != 0) return false;
  JsonDocument request;
  const uint32_t id = nextId++;
  request["id"] = id;
  request["type"] = "call_service";
  request["domain"] = call.domain;
  request["service"] = call.service;
  request["target"]["entity_id"] = call.entityId;
  // The model writes numbers itself, so they go out exactly as shown.
  if (call.dataNumeric) {
    request["service_data"][call.dataKey] = serialized(call.dataValue);
  } else if (!call.dataKey.empty()) {
    request["service_data"][call.dataKey] = call.dataValue;
  }
  if (!send(request)) return false;
  pendingCallId = id;
  callSentMs = millis();
  if (call.dataKey.empty()) {
    LOG_INF("HA", "Call %s.%s for %s", call.domain.c_str(), call.service.c_str(), call.entityId.c_str());
  } else {
    LOG_INF("HA", "Call %s.%s for %s, %s=%s", call.domain.c_str(), call.service.c_str(), call.entityId.c_str(),
            call.dataKey.c_str(), call.dataValue.c_str());
  }
  return true;
}

void HaClient::finishCall(const bool success, const char* error) {
  pendingCallId = 0;
  callOutcome = success ? CallOutcome::Done : CallOutcome::Failed;
  callErrorText = success ? "" : (*error ? error : "error");
  if (!success) LOG_ERR("HA", "Call failed: %s", error);
}

void HaClient::onSocketEvent(const WStype_t type, const uint8_t* payload, const size_t length) {
  switch (type) {
    case WStype_CONNECTED:
      LOG_INF("HA", "WebSocket connected");
      // A failed send of an earlier connection must not close this one.
      subscribeFailed = false;
      break;
    case WStype_TEXT:
      onMessage(reinterpret_cast<const char*>(payload), length);
      break;
    case WStype_DISCONNECTED:
      onDisconnected();
      break;
    case WStype_FRAGMENT_TEXT_START:
    case WStype_FRAGMENT:
    case WStype_FRAGMENT_FIN:
      LOG_ERR("HA", "Fragmented message ignored");
      break;
    default:
      break;
  }
}

void HaClient::onMessage(const char* text, const size_t length) {
  JsonDocument doc;
  const DeserializationError error =
      deserializeJson(doc, text, length, DeserializationOption::NestingLimit(MAX_JSON_NESTING));
  if (error) {
    LOG_ERR("HA", "Bad message (%u bytes): %s", static_cast<unsigned>(length), error.c_str());
    return;
  }
  const char* type = doc["type"] | "";
  const uint32_t id = doc["id"] | 0U;

  if (strcmp(type, "event") == 0 && isSubscription(id)) {
    JsonVariantConst event = doc["event"];
    if (model.applyEvent(event)) valuesChanged = true;
    if (event["a"].is<JsonObjectConst>()) markBatchLoaded(id);
  } else if (strcmp(type, "result") == 0) {
    if (id == configId) {
      onConfigResult(doc.as<JsonVariantConst>());
    } else if (id != 0 && id == pendingCallId) {
      finishCall(doc["success"] | false, doc["error"]["message"] | "");
    } else if (isSubscription(id) && !(doc["success"] | false)) {
      // Its rows keep showing "..."; the other batches still go live.
      LOG_ERR("HA", "Subscription %u failed: %s", static_cast<unsigned>(id), doc["error"]["message"] | "");
      markBatchLoaded(id);
    }
  } else if (strcmp(type, "auth_required") == 0) {
    JsonDocument auth;
    auth["type"] = "auth";
    auth["access_token"] = token;
    send(auth);
  } else if (strcmp(type, "auth_ok") == 0) {
    LOG_INF("HA", "Logged in to Home Assistant %s", doc["ha_version"] | "?");
    failedAttempts = 0;
    requestConfig();
  } else if (strcmp(type, "auth_invalid") == 0) {
    LOG_ERR("HA", "Login rejected: %s", doc["message"] | "");
    stop(LinkState::AuthFailed);
  }
}

void HaClient::markBatchLoaded(const uint32_t id) {
  const size_t batch = id - firstSubscribeId;
  if (batchLoaded[batch]) return;
  batchLoaded[batch] = true;
  if (!std::all_of(batchLoaded.begin(), batchLoaded.end(), [](const bool loaded) { return loaded; })) return;
  linkState = LinkState::Live;
  wasLive = true;
  loadingDrops = 0;
  retryDelayMs = FIRST_RETRY_MS;
  socket.setReconnectInterval(retryDelayMs);
  const HalMemory::HeapStats internal = HalMemory::getInternalHeap();
  LOG_INF("HA", "Live: %u entities; internal heap free %u, largest %u; stack left %u",
          static_cast<unsigned>(model.entityIds().size()), static_cast<unsigned>(internal.freeBytes),
          static_cast<unsigned>(internal.largestBlockBytes),
          static_cast<unsigned>(uxTaskGetStackHighWaterMark(nullptr)));
}

void HaClient::onConfigResult(JsonVariantConst reply) {
  if (!(reply["success"] | false)) {
    problemText = reply["error"]["message"] | "";
    LOG_ERR("HA", "Dashboard '%s' not loaded: %s", dashboard.c_str(), problemText.c_str());
    stop(LinkState::DashboardError, DashboardProblem::NotFound);
    return;
  }
  switch (model.loadConfig(reply["result"])) {
    case ConfigResult::Strategy:
      stop(LinkState::DashboardError, DashboardProblem::AutoGenerated);
      return;
    case ConfigResult::NoEntities:
      stop(LinkState::DashboardError, DashboardProblem::NoEntities);
      return;
    case ConfigResult::Ok:
      break;
  }
  layoutChanged = true;
  subscribeEntities();
}

void HaClient::onDisconnected() {
  if (stopped) return;
  LOG_INF("HA", "Disconnected");
  // A failed subscribe send says nothing about the dashboard's size.
  const bool subscribeLost = std::exchange(subscribeFailed, false);
  if (pendingCallId != 0) finishCall(false, "connection lost");
  if (linkState == LinkState::Loading && !subscribeLost && ++loadingDrops >= MAX_LOADING_DROPS) {
    stop(LinkState::DashboardError, DashboardProblem::TooLarge);
    return;
  }
  const bool wasConnecting = linkState == LinkState::Connecting;
  linkState = LinkState::Connecting;
  // Back off after a failed connect, and after a failed send so that a lasting
  // fault does not reload the dashboard every 2 s.
  if (wasConnecting || subscribeLost) retryDelayMs = std::min(retryDelayMs * 2, MAX_RETRY_MS);
  if (wasConnecting && failedAttempts < UINT8_MAX) ++failedAttempts;
  socket.setReconnectInterval(retryDelayMs);
}

void HaClient::requestConfig() {
  linkState = LinkState::Loading;
  JsonDocument request;
  configId = nextId++;
  request["id"] = configId;
  request["type"] = "lovelace/config";
  if (dashboard.empty()) {
    request["url_path"] = nullptr;
  } else {
    request["url_path"] = dashboard;
  }
  send(request);
}

void HaClient::subscribeEntities() {
  model.clearStates();
  const std::vector<std::string> ids = model.entityIds();
  const size_t batches = (ids.size() + SUBSCRIBE_BATCH - 1) / SUBSCRIBE_BATCH;
  batchLoaded.assign(batches, false);
  firstSubscribeId = nextId;
  for (size_t start = 0; start < ids.size(); start += SUBSCRIBE_BATCH) {
    JsonDocument request;
    request["id"] = nextId++;
    request["type"] = "subscribe_entities";
    JsonArray entityIds = request["entity_ids"].to<JsonArray>();
    for (size_t i = start; i < std::min(ids.size(), start + SUBSCRIBE_BATCH); ++i) entityIds.add(ids[i]);
    // Without its first state the dashboard would stay loading: reconnect and
    // start over. Raised during the send, because a lost connection makes the
    // library report the disconnect inside it.
    subscribeFailed = true;
    if (!send(request)) break;
    subscribeFailed = false;
  }
  endSubscribeId = nextId;
}

bool HaClient::send(const JsonDocument& message) {
  String text;
  serializeJson(message, text);
  if (socket.sendTXT(text)) return true;
  LOG_ERR("HA", "Send failed (%s)", message["type"] | "");
  return false;
}

void HaClient::stop(const LinkState state, const DashboardProblem problem) {
  linkState = state;
  dashboardProblem = problem;
  end();
}

}  // namespace ha

#endif  // CROSSPOINT_HA_DASHBOARD
