#if CROSSPOINT_HA_DASHBOARD

#include "HaDashboardModel.h"

#include <algorithm>
#include <cstring>
#include <string_view>

namespace ha {

namespace {

// Stacks and grids nest cards; deeper configs are cut off rather than recursed.
constexpr size_t MAX_CARD_DEPTH = 12;
constexpr const char* SWITCH_DOMAINS[] = {"light", "switch", "input_boolean", "fan"};
constexpr const char* PRESS_DOMAINS[] = {"script", "scene", "button", "input_button"};
constexpr const char* SELECT_DOMAINS[] = {"select", "input_select"};
// Options past this are left out: a longer list is not usable with page buttons.
constexpr size_t MAX_OPTIONS = 64;

bool hasEntity(const HaView& view, const char* entityId) {
  return std::any_of(view.rows.begin(), view.rows.end(),
                     [entityId](const HaRow& row) { return row.entityId == entityId; });
}

void addEntity(HaView& view, const char* entityId, const char* name) {
  if (!entityId || !strchr(entityId, '.') || hasEntity(view, entityId)) return;
  view.rows.push_back({entityId, name ? name : ""});
}

void addHeading(HaView& view, const char* text) {
  if (text && *text) view.rows.push_back({"", text});
}

void walkCard(HaView& view, JsonVariantConst card, const size_t depth) {
  if (depth > MAX_CARD_DEPTH || !card.is<JsonObjectConst>()) return;
  const char* type = card["type"] | "";
  if (strcmp(type, "heading") == 0) {
    addHeading(view, card["heading"].as<const char*>());
  } else {
    addHeading(view, card["title"].as<const char*>());
  }
  addEntity(view, card["entity"].as<const char*>(), card["name"].as<const char*>());
  for (JsonVariantConst item : card["entities"].as<JsonArrayConst>()) {
    if (item.is<const char*>()) {
      addEntity(view, item.as<const char*>(), nullptr);
    } else if (item["entity"].is<const char*>()) {
      addEntity(view, item["entity"].as<const char*>(), item["name"].as<const char*>());
    } else if (strcmp(item["type"] | "", "section") == 0) {
      addHeading(view, item["label"].as<const char*>());
    }
  }
  for (JsonVariantConst child : card["cards"].as<JsonArrayConst>()) walkCard(view, child, depth + 1);
  walkCard(view, card["card"], depth + 1);
}

// Drops headings with no entity row before the next heading or the end.
void pruneEmptyHeadings(HaView& view) {
  std::vector<HaRow> kept;
  kept.reserve(view.rows.size());
  for (size_t i = 0; i < view.rows.size(); ++i) {
    const bool heading = view.rows[i].entityId.empty();
    const bool nextIsEntity = i + 1 < view.rows.size() && !view.rows[i + 1].entityId.empty();
    if (!heading || nextIsEntity) kept.push_back(std::move(view.rows[i]));
  }
  view.rows = std::move(kept);
}

std::string_view domainOf(const std::string_view entityId) { return entityId.substr(0, entityId.find('.')); }

template <size_t N>
bool inDomains(const std::string_view entityId, const char* const (&domains)[N]) {
  const std::string_view domain = domainOf(entityId);
  return std::any_of(std::begin(domains), std::end(domains), [&](const char* name) { return domain == name; });
}

void setIfChanged(std::string& field, const char* value, bool& changed) {
  if (field == value) return;
  field = value;
  changed = true;
}

void setOptions(std::vector<std::string>& field, JsonArrayConst values, bool& changed) {
  std::vector<std::string> next;
  next.reserve(std::min<size_t>(values.size(), MAX_OPTIONS));
  for (JsonVariantConst value : values) {
    if (next.size() >= MAX_OPTIONS) break;
    if (value.is<const char*>()) next.emplace_back(value.as<const char*>());
  }
  if (next == field) return;
  field = std::move(next);
  changed = true;
}

const std::vector<std::string> NO_OPTIONS;

}  // namespace

ConfigResult HaDashboardModel::loadConfig(JsonVariantConst config) {
  viewList.clear();
  JsonArrayConst views = config["views"].as<JsonArrayConst>();
  if (views.size() == 0 && config["strategy"].is<JsonObjectConst>()) return ConfigResult::Strategy;

  for (JsonVariantConst viewConfig : views) {
    HaView view;
    view.title = viewConfig["title"] | (viewConfig["path"] | "");
    for (JsonVariantConst badge : viewConfig["badges"].as<JsonArrayConst>()) {
      addEntity(view, badge.is<const char*>() ? badge.as<const char*>() : badge["entity"].as<const char*>(),
                badge["name"].as<const char*>());
    }
    for (JsonVariantConst card : viewConfig["cards"].as<JsonArrayConst>()) walkCard(view, card, 0);
    for (JsonVariantConst section : viewConfig["sections"].as<JsonArrayConst>()) walkCard(view, section, 0);
    pruneEmptyHeadings(view);
    if (!view.rows.empty()) viewList.push_back(std::move(view));
  }
  return viewList.empty() ? ConfigResult::NoEntities : ConfigResult::Ok;
}

bool HaDashboardModel::applyEvent(JsonVariantConst event) {
  bool changed = false;
  for (JsonPairConst added : event["a"].as<JsonObjectConst>()) {
    JsonVariantConst attributes = added.value()["a"];
    HaEntityState& entity = states[added.key().c_str()];
    setIfChanged(entity.state, added.value()["s"] | "", changed);
    setIfChanged(entity.unit, attributes["unit_of_measurement"] | "", changed);
    setIfChanged(entity.friendlyName, attributes["friendly_name"] | "", changed);
    if (inDomains(added.key().c_str(), SELECT_DOMAINS)) {
      setOptions(entity.options, attributes["options"].as<JsonArrayConst>(), changed);
    }
  }
  for (JsonPairConst diff : event["c"].as<JsonObjectConst>()) {
    const auto it = states.find(diff.key().c_str());
    if (it == states.end()) continue;
    HaEntityState& entity = it->second;
    JsonVariantConst plus = diff.value()["+"];
    if (plus["s"].is<const char*>()) setIfChanged(entity.state, plus["s"].as<const char*>(), changed);
    JsonVariantConst attributes = plus["a"];
    if (attributes["unit_of_measurement"].is<const char*>()) {
      setIfChanged(entity.unit, attributes["unit_of_measurement"].as<const char*>(), changed);
    }
    if (attributes["friendly_name"].is<const char*>()) {
      setIfChanged(entity.friendlyName, attributes["friendly_name"].as<const char*>(), changed);
    }
    if (attributes["options"].is<JsonArrayConst>() && inDomains(it->first, SELECT_DOMAINS)) {
      setOptions(entity.options, attributes["options"].as<JsonArrayConst>(), changed);
    }
    for (JsonVariantConst removed : diff.value()["-"]["a"].as<JsonArrayConst>()) {
      const char* key = removed | "";
      if (strcmp(key, "unit_of_measurement") == 0) setIfChanged(entity.unit, "", changed);
      if (strcmp(key, "friendly_name") == 0) setIfChanged(entity.friendlyName, "", changed);
      if (strcmp(key, "options") == 0) setOptions(entity.options, JsonArrayConst(), changed);
    }
  }
  for (JsonVariantConst removed : event["r"].as<JsonArrayConst>()) {
    if (states.erase(removed | "") > 0) changed = true;
  }
  return changed;
}

std::vector<std::string> HaDashboardModel::entityIds() const {
  std::vector<std::string> ids;
  for (const HaView& view : viewList) {
    for (const HaRow& row : view.rows) {
      if (!row.entityId.empty() && std::find(ids.begin(), ids.end(), row.entityId) == ids.end()) {
        ids.push_back(row.entityId);
      }
    }
  }
  return ids;
}

const HaEntityState* HaDashboardModel::stateOf(const std::string& entityId) const {
  const auto it = states.find(entityId);
  return it == states.end() ? nullptr : &it->second;
}

std::string HaDashboardModel::friendlyName(const HaRow& row) const {
  const HaEntityState* entity = stateOf(row.entityId);
  return entity ? entity->friendlyName : std::string();
}

// Length of the leading words that every friendly name in the row's group
// shares, such as the device name; 0 when there is nothing safe to strip.
size_t HaDashboardModel::sharedPrefixLength(const size_t view, const size_t row) const {
  const std::vector<HaRow>& rows = viewList[view].rows;
  size_t start = row;
  while (start > 0 && !rows[start - 1].entityId.empty()) --start;
  size_t end = row;
  while (end < rows.size() && !rows[end].entityId.empty()) ++end;

  std::vector<std::string> names;
  for (size_t i = start; i < end; ++i) {
    if (!rows[i].name.empty()) continue;
    std::string name = friendlyName(rows[i]);
    if (!name.empty()) names.push_back(std::move(name));
  }
  if (names.size() < 2) return 0;

  size_t common = names[0].size();
  for (const std::string& name : names) {
    size_t i = 0;
    while (i < common && i < name.size() && name[i] == names[0][i]) ++i;
    common = i;
  }
  // Cut at the last space inside the shared part, and keep at least one word of every name.
  while (common > 0 && names[0][common - 1] != ' ') --common;
  for (const std::string& name : names) {
    if (name.size() <= common) return 0;
  }
  return common;
}

std::string HaDashboardModel::rowLabel(const size_t view, const size_t row) const {
  const HaRow& entry = viewList[view].rows[row];
  if (!entry.name.empty()) return entry.name;
  const std::string name = friendlyName(entry);
  if (name.empty()) return entry.entityId;
  return name.substr(sharedPrefixLength(view, row));
}

std::string HaDashboardModel::rowValue(const size_t view, const size_t row) const {
  const HaRow& entry = viewList[view].rows[row];
  if (entry.entityId.empty()) return {};
  const HaEntityState* entity = stateOf(entry.entityId);
  if (!entity) return "...";
  if (rowAction(view, row) == RowAction::Press) {
    // A scene's or button's state is the time it last ran; show what Confirm does.
    const std::string_view domain = domainOf(entry.entityId);
    if (domain == "script") return entity->state == "on" ? "Running" : "Run";
    return domain == "scene" ? "Activate" : "Press";
  }
  if (entity->state == "unknown") return "--";
  if (entity->unit.empty()) return entity->state;
  return entity->state + " " + entity->unit;
}

bool HaDashboardModel::rowSwitch(const size_t view, const size_t row, bool& on) const {
  const HaRow& entry = viewList[view].rows[row];
  if (entry.entityId.empty() || !inDomains(entry.entityId, SWITCH_DOMAINS)) return false;
  const HaEntityState* entity = stateOf(entry.entityId);
  if (!entity || (entity->state != "on" && entity->state != "off")) return false;
  on = entity->state == "on";
  return true;
}

RowAction HaDashboardModel::rowAction(const size_t view, const size_t row) const {
  const HaRow& entry = viewList[view].rows[row];
  if (entry.entityId.empty()) return RowAction::None;
  const HaEntityState* entity = stateOf(entry.entityId);
  if (!entity || entity->state == "unavailable") return RowAction::None;
  if (inDomains(entry.entityId, SWITCH_DOMAINS)) {
    return entity->state == "on" || entity->state == "off" ? RowAction::Toggle : RowAction::None;
  }
  if (inDomains(entry.entityId, PRESS_DOMAINS)) return RowAction::Press;
  if (inDomains(entry.entityId, SELECT_DOMAINS) && !entity->options.empty()) return RowAction::Select;
  return RowAction::None;
}

bool HaDashboardModel::rowCall(const size_t view, const size_t row, const bool shownOn, HaServiceCall& call) const {
  const RowAction action = rowAction(view, row);
  if (action == RowAction::None) return false;
  const HaRow& entry = viewList[view].rows[row];
  call.domain = std::string(domainOf(entry.entityId));
  call.entityId = entry.entityId;
  call.option.clear();
  switch (action) {
    case RowAction::Toggle:
      call.service = shownOn ? "turn_off" : "turn_on";
      break;
    case RowAction::Press:
      call.service = call.domain == "script" || call.domain == "scene" ? "turn_on" : "press";
      break;
    case RowAction::Select:
      call.service = "select_option";
      break;
    case RowAction::None:
      return false;
  }
  return true;
}

const std::vector<std::string>& HaDashboardModel::rowOptions(const size_t view, const size_t row) const {
  if (rowAction(view, row) != RowAction::Select) return NO_OPTIONS;
  return stateOf(viewList[view].rows[row].entityId)->options;
}

std::string HaDashboardModel::rowState(const size_t view, const size_t row) const {
  const HaEntityState* entity = stateOf(viewList[view].rows[row].entityId);
  return entity ? entity->state : std::string();
}

}  // namespace ha

#endif  // CROSSPOINT_HA_DASHBOARD
