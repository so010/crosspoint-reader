#if CROSSPOINT_HA_DASHBOARD

#include "HaDashboardModel.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <string_view>
#include <type_traits>
#include <utility>

namespace ha {

namespace {

// Stacks and grids nest cards; deeper configs are cut off rather than recursed.
constexpr size_t MAX_CARD_DEPTH = 12;
constexpr const char* SWITCH_DOMAINS[] = {"light", "switch", "input_boolean", "fan"};
constexpr const char* PRESS_DOMAINS[] = {"script", "scene", "button", "input_button"};
constexpr const char* SELECT_DOMAINS[] = {"select", "input_select"};
// Options past this are left out: a longer list is not usable with page buttons.
constexpr size_t MAX_OPTIONS = 64;
// Light color modes with a brightness: all but "onoff" and "unknown" (Home Assistant's COLOR_MODES_BRIGHTNESS).
constexpr const char* BRIGHTNESS_MODES[] = {"brightness", "color_temp", "hs", "xy", "rgb", "rgbw", "rgbww", "white"};
constexpr int BRIGHTNESS_LEVEL_STEP = 10;
// Cover positions besides Open and Close.
constexpr int COVER_POSITIONS[] = {25, 50, 75};
// Target temperatures in a climate list; the step grows until the range fits.
constexpr size_t MAX_TEMPERATURES = 40;
constexpr float TEMPERATURE_STEPS[] = {0.5f, 1.0f, 2.0f, 5.0f, 10.0f};

// supported_features bits (Home Assistant CoverEntityFeature, ClimateEntityFeature).
constexpr uint32_t COVER_OPEN = 1;
constexpr uint32_t COVER_CLOSE = 2;
constexpr uint32_t COVER_SET_POSITION = 4;
constexpr uint32_t COVER_STOP = 8;
constexpr uint32_t CLIMATE_TARGET_TEMPERATURE = 1;
constexpr uint32_t CLIMATE_PRESET_MODE = 16;

constexpr const char* HEADING_POSITION = "Position";
constexpr const char* HEADING_TEMPERATURE = "Temperature";
constexpr const char* HEADING_MODE = "Mode";
constexpr const char* HEADING_PRESET = "Preset";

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

template <typename T>
void setValue(T& field, const T value, bool& changed) {
  // NaN marks "not reported" and must compare equal to itself.
  if constexpr (std::is_floating_point_v<T>) {
    if (field == value || (std::isnan(field) && std::isnan(value))) return;
  } else {
    if (field == value) return;
  }
  field = value;
  changed = true;
}

void setStrings(std::vector<std::string>& field, JsonArrayConst values, bool& changed) {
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

float numberOr(JsonVariantConst value, const float fallback) {
  return value.is<float>() ? value.as<float>() : fallback;
}

// The attribute groups an entity keeps, by domain.
enum DomainKind : uint8_t {
  KIND_OTHER = 1,
  KIND_SELECT = 2,
  KIND_LIGHT = 4,
  KIND_COVER = 8,
  KIND_CLIMATE = 16,
};
constexpr uint8_t KIND_ANY = 0xFF;

uint8_t kindOf(const std::string_view entityId) {
  if (inDomains(entityId, SELECT_DOMAINS)) return KIND_SELECT;
  const std::string_view domain = domainOf(entityId);
  if (domain == "light") return KIND_LIGHT;
  if (domain == "cover") return KIND_COVER;
  if (domain == "climate") return KIND_CLIMATE;
  return KIND_OTHER;
}

// Stores one attribute; a null value (absent or removed) stores "not reported".
using AttributeSetter = void (*)(HaEntityState&, JsonVariantConst, bool&);

struct AttributeRule {
  const char* key;
  uint8_t kinds;
  AttributeSetter set;
};

constexpr AttributeRule ATTRIBUTES[] = {
    {"unit_of_measurement", KIND_ANY,
     [](HaEntityState& e, JsonVariantConst v, bool& c) { setIfChanged(e.unit, v | "", c); }},
    {"friendly_name", KIND_ANY,
     [](HaEntityState& e, JsonVariantConst v, bool& c) { setIfChanged(e.friendlyName, v | "", c); }},
    {"options", KIND_SELECT,
     [](HaEntityState& e, JsonVariantConst v, bool& c) { setStrings(e.options, v.as<JsonArrayConst>(), c); }},
    {"supported_features", KIND_COVER | KIND_CLIMATE,
     [](HaEntityState& e, JsonVariantConst v, bool& c) { setValue(e.features, v | uint32_t{0}, c); }},
    {"brightness", KIND_LIGHT,
     [](HaEntityState& e, JsonVariantConst v, bool& c) {
       const float value = numberOr(v, -1.0f);
       setValue(e.brightness, static_cast<int16_t>(value < 0 ? -1 : std::lround(std::min(value, 255.0f))), c);
     }},
    {"supported_color_modes", KIND_LIGHT,
     [](HaEntityState& e, JsonVariantConst v, bool& c) {
       bool dimmable = false;
       for (JsonVariantConst mode : v.as<JsonArrayConst>()) {
         const char* name = mode | "";
         dimmable = dimmable || std::any_of(std::begin(BRIGHTNESS_MODES), std::end(BRIGHTNESS_MODES),
                                            [name](const char* m) { return strcmp(name, m) == 0; });
       }
       setValue(e.dimmable, dimmable, c);
     }},
    {"current_position", KIND_COVER,
     [](HaEntityState& e, JsonVariantConst v, bool& c) {
       const float value = numberOr(v, -1.0f);
       setValue(e.position, static_cast<int8_t>(value < 0 ? -1 : std::lround(std::min(value, 100.0f))), c);
     }},
    {"temperature", KIND_CLIMATE,
     [](HaEntityState& e, JsonVariantConst v, bool& c) { setValue(e.targetTemperature, numberOr(v, NAN), c); }},
    {"min_temp", KIND_CLIMATE,
     [](HaEntityState& e, JsonVariantConst v, bool& c) { setValue(e.minTemperature, numberOr(v, NAN), c); }},
    {"max_temp", KIND_CLIMATE,
     [](HaEntityState& e, JsonVariantConst v, bool& c) { setValue(e.maxTemperature, numberOr(v, NAN), c); }},
    {"target_temp_step", KIND_CLIMATE,
     [](HaEntityState& e, JsonVariantConst v, bool& c) { setValue(e.temperatureStep, numberOr(v, NAN), c); }},
    {"hvac_modes", KIND_CLIMATE,
     [](HaEntityState& e, JsonVariantConst v, bool& c) { setStrings(e.hvacModes, v.as<JsonArrayConst>(), c); }},
    {"preset_modes", KIND_CLIMATE,
     [](HaEntityState& e, JsonVariantConst v, bool& c) { setStrings(e.presetModes, v.as<JsonArrayConst>(), c); }},
    {"preset_mode", KIND_CLIMATE,
     [](HaEntityState& e, JsonVariantConst v, bool& c) { setIfChanged(e.presetMode, v | "", c); }},
};

const AttributeRule* ruleFor(const char* key, const uint8_t kind) {
  for (const AttributeRule& rule : ATTRIBUTES) {
    if ((rule.kinds & kind) != 0 && strcmp(rule.key, key) == 0) return &rule;
  }
  return nullptr;
}

// A number for a label and for service_data: at most 2 decimals, no trailing zeros.
std::string formatNumber(float value) {
  if (std::fabs(value) < 0.005f) value = 0;
  char text[24];
  snprintf(text, sizeof(text), "%.2f", static_cast<double>(value));
  std::string result(text);
  while (result.back() == '0') result.pop_back();
  if (result.back() == '.') result.pop_back();
  return result;
}

// The target temperatures a climate list offers: count entries from first in step.
struct TemperatureGrid {
  float first = 0;
  float step = 0;
  size_t count = 0;
};

// The entity's own step, else a coarser one that fits MAX_TEMPERATURES. A
// coarser grid starts at a multiple of its step: 5, 6, ... rather than 4.5, 5.5, ...
TemperatureGrid temperatureGrid(const HaEntityState& entity) {
  TemperatureGrid grid;
  if ((entity.features & CLIMATE_TARGET_TEMPERATURE) == 0) return grid;
  const float range = entity.maxTemperature - entity.minTemperature;
  if (!std::isfinite(range) || range < 0) return grid;
  const float base = entity.temperatureStep > 0 ? entity.temperatureStep : TEMPERATURE_STEPS[0];
  if (range / base + 1 <= MAX_TEMPERATURES) {
    grid.first = entity.minTemperature;
    grid.step = base;
  } else {
    for (const float step : TEMPERATURE_STEPS) {
      if (step > base && range / step + 1 <= MAX_TEMPERATURES) {
        grid.step = step;
        break;
      }
    }
    if (grid.step == 0) return grid;
    grid.first = std::ceil(entity.minTemperature / grid.step - 0.001f) * grid.step;
  }
  const float span = entity.maxTemperature - grid.first;
  grid.count = span < 0 ? 0 : static_cast<size_t>(span / grid.step + 0.001f) + 1;
  return grid;
}

int brightnessLevel(const HaEntityState& entity) {
  if (entity.brightness < 0) return -1;
  return static_cast<int>(std::lround(entity.brightness * 100.0f / 255.0f));
}

bool hasChoices(const uint8_t kind, const HaEntityState& entity) {
  switch (kind) {
    case KIND_SELECT:
      return !entity.options.empty();
    case KIND_LIGHT:
      return entity.dimmable && (entity.state == "on" || entity.state == "off");
    case KIND_COVER:
      return (entity.features & (COVER_OPEN | COVER_CLOSE | COVER_STOP | COVER_SET_POSITION)) != 0;
    case KIND_CLIMATE:
      return temperatureGrid(entity).count > 0 || !entity.hvacModes.empty() ||
             ((entity.features & CLIMATE_PRESET_MODE) != 0 && !entity.presetModes.empty());
    default:
      return false;
  }
}

HaChoice choice(std::string label, const char* service, const bool current) {
  HaChoice entry;
  entry.label = std::move(label);
  entry.service = service;
  entry.marked = current;
  entry.current = current;
  return entry;
}

HaChoice choice(std::string label, const char* service, const char* dataKey, std::string value, const bool numeric,
                const bool current) {
  HaChoice entry = choice(std::move(label), service, current);
  entry.dataKey = dataKey;
  entry.dataValue = std::move(value);
  entry.numeric = numeric;
  return entry;
}

void addStringChoices(std::vector<HaChoice>& choices, const std::vector<std::string>& values, const char* heading,
                      const char* service, const char* dataKey, const std::string& current) {
  for (const std::string& value : values) {
    if (choices.size() >= MAX_OPTIONS) return;
    choices.push_back(choice(value, service, dataKey, value, false, value == current));
    if (heading) {
      choices.back().heading = heading;
      heading = nullptr;
    }
  }
}

void lightChoices(const HaEntityState& entity, std::vector<HaChoice>& choices) {
  const bool on = entity.state == "on";
  const int level = on ? brightnessLevel(entity) : -1;
  // The level the row shows, to the nearest step; below half a step "On" is marked instead.
  const bool levelListed = level >= BRIGHTNESS_LEVEL_STEP / 2;
  const int nearest = (level + BRIGHTNESS_LEVEL_STEP / 2) / BRIGHTNESS_LEVEL_STEP * BRIGHTNESS_LEVEL_STEP;
  choices.reserve(2 + 100 / BRIGHTNESS_LEVEL_STEP);
  choices.push_back(choice("Off", "turn_off", !on));
  // "On" keeps the light's last brightness, so it changes nothing on a light that is on.
  choices.push_back(choice("On", "turn_on", on));
  choices.back().marked = on && !levelListed;
  for (int pct = BRIGHTNESS_LEVEL_STEP; pct <= 100; pct += BRIGHTNESS_LEVEL_STEP) {
    // Home Assistant sets brightness to pct * 2.55 rounded half to even, so
    // either neighbour of a .5 value counts.
    const bool exact = on && std::abs(entity.brightness * 100 - pct * 255) <= 50;
    choices.push_back(choice(std::to_string(pct) + "%", "turn_on", "brightness_pct", std::to_string(pct), true, exact));
    choices.back().marked = levelListed && pct == nearest;
  }
}

void coverChoices(const HaEntityState& entity, std::vector<HaChoice>& choices) {
  choices.reserve(3 + std::size(COVER_POSITIONS));
  if (entity.features & COVER_OPEN) {
    choices.push_back(
        choice("Open", "open_cover", entity.state == "open" && (entity.position < 0 || entity.position == 100)));
  }
  if (entity.features & COVER_CLOSE) choices.push_back(choice("Close", "close_cover", entity.state == "closed"));
  // Stop is never current: it must always be sent.
  if (entity.features & COVER_STOP) choices.push_back(choice("Stop", "stop_cover", false));
  if (entity.features & COVER_SET_POSITION) {
    const char* heading = HEADING_POSITION;
    for (const int pct : COVER_POSITIONS) {
      choices.push_back(choice(std::to_string(pct) + "%", "set_cover_position", "position", std::to_string(pct), true,
                               entity.position == pct));
      choices.back().heading = std::exchange(heading, nullptr);
    }
  }
}

void climateChoices(const HaEntityState& entity, std::vector<HaChoice>& choices) {
  const TemperatureGrid grid = temperatureGrid(entity);
  choices.reserve(std::min(grid.count + entity.hvacModes.size() + entity.presetModes.size(), MAX_OPTIONS));
  // The entry nearest the target is marked even when the target is between entries.
  const bool hasTarget = std::isfinite(entity.targetTemperature) && grid.count > 0;
  const long nearest = hasTarget ? std::clamp(std::lround((entity.targetTemperature - grid.first) / grid.step), 0L,
                                              static_cast<long>(grid.count) - 1)
                                 : -1;
  const char* heading = HEADING_TEMPERATURE;
  for (size_t i = 0; i < grid.count; ++i) {
    const float value = grid.first + static_cast<float>(i) * grid.step;
    const std::string text = formatNumber(value);
    const bool exact = hasTarget && std::fabs(value - entity.targetTemperature) < 0.005f;
    choices.push_back(choice(text + "°", "set_temperature", "temperature", text, true, exact));
    choices.back().marked = static_cast<long>(i) == nearest;
    choices.back().heading = std::exchange(heading, nullptr);
  }
  addStringChoices(choices, entity.hvacModes, HEADING_MODE, "set_hvac_mode", "hvac_mode", entity.state);
  if (entity.features & CLIMATE_PRESET_MODE) {
    addStringChoices(choices, entity.presetModes, HEADING_PRESET, "set_preset_mode", "preset_mode", entity.presetMode);
  }
}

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
    const uint8_t kind = kindOf(added.key().c_str());
    HaEntityState& entity = states[added.key().c_str()];
    setIfChanged(entity.state, added.value()["s"] | "", changed);
    // A full state: an attribute it leaves out is not reported.
    for (const AttributeRule& rule : ATTRIBUTES) {
      if (rule.kinds & kind) rule.set(entity, attributes[rule.key], changed);
    }
  }
  for (JsonPairConst diff : event["c"].as<JsonObjectConst>()) {
    const auto it = states.find(diff.key().c_str());
    if (it == states.end()) continue;
    HaEntityState& entity = it->second;
    const uint8_t kind = kindOf(it->first);
    JsonVariantConst plus = diff.value()["+"];
    if (plus["s"].is<const char*>()) setIfChanged(entity.state, plus["s"].as<const char*>(), changed);
    // A diff carries only the attributes that changed, each with its full new value.
    for (JsonPairConst attribute : plus["a"].as<JsonObjectConst>()) {
      if (const AttributeRule* rule = ruleFor(attribute.key().c_str(), kind))
        rule->set(entity, attribute.value(), changed);
    }
    for (JsonVariantConst removed : diff.value()["-"]["a"].as<JsonArrayConst>()) {
      if (const AttributeRule* rule = ruleFor(removed | "", kind)) rule->set(entity, JsonVariantConst(), changed);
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
  const uint8_t kind = kindOf(entry.entityId);
  if (rowAction(view, row) == RowAction::Press) {
    // A scene's or button's state is the time it last ran; show what Confirm does.
    const std::string_view domain = domainOf(entry.entityId);
    if (domain == "script") return entity->state == "on" ? "Running" : "Run";
    return domain == "scene" ? "Activate" : "Press";
  }
  if (entity->state == "unknown") return "--";
  if (kind == KIND_LIGHT && entity->dimmable && entity->state == "on" && entity->brightness >= 0) {
    return std::to_string(brightnessLevel(*entity)) + "%";
  }
  if (kind == KIND_COVER && entity->position >= 0 && entity->state != "closed") {
    return entity->state + " " + std::to_string(entity->position) + "%";
  }
  if (kind == KIND_CLIMATE && entity->state != "off" && std::isfinite(entity->targetTemperature)) {
    return entity->state + " " + formatNumber(entity->targetTemperature) + "°";
  }
  if (entity->unit.empty()) return entity->state;
  return entity->state + " " + entity->unit;
}

bool HaDashboardModel::rowSwitch(const size_t view, const size_t row, bool& on) const {
  if (rowAction(view, row) != RowAction::Toggle) return false;
  on = stateOf(viewList[view].rows[row].entityId)->state == "on";
  return true;
}

RowAction HaDashboardModel::rowAction(const size_t view, const size_t row) const {
  const HaRow& entry = viewList[view].rows[row];
  if (entry.entityId.empty()) return RowAction::None;
  const HaEntityState* entity = stateOf(entry.entityId);
  if (!entity || entity->state == "unavailable") return RowAction::None;
  if (hasChoices(kindOf(entry.entityId), *entity)) return RowAction::Choose;
  if (inDomains(entry.entityId, SWITCH_DOMAINS)) {
    return entity->state == "on" || entity->state == "off" ? RowAction::Toggle : RowAction::None;
  }
  if (inDomains(entry.entityId, PRESS_DOMAINS)) return RowAction::Press;
  return RowAction::None;
}

bool HaDashboardModel::rowCall(const size_t view, const size_t row, const bool shownOn, HaServiceCall& call) const {
  const RowAction action = rowAction(view, row);
  if (action == RowAction::None) return false;
  const HaRow& entry = viewList[view].rows[row];
  call = HaServiceCall{};
  call.domain = std::string(domainOf(entry.entityId));
  call.entityId = entry.entityId;
  switch (action) {
    case RowAction::Toggle:
      call.service = shownOn ? "turn_off" : "turn_on";
      break;
    case RowAction::Press:
      call.service = call.domain == "script" || call.domain == "scene" ? "turn_on" : "press";
      break;
    case RowAction::Choose:
      break;
    case RowAction::None:
      return false;
  }
  return true;
}

std::vector<HaChoice> HaDashboardModel::rowChoices(const size_t view, const size_t row) const {
  std::vector<HaChoice> choices;
  if (rowAction(view, row) != RowAction::Choose) return choices;
  const std::string& entityId = viewList[view].rows[row].entityId;
  const HaEntityState& entity = *stateOf(entityId);
  switch (kindOf(entityId)) {
    case KIND_SELECT:
      choices.reserve(entity.options.size());
      addStringChoices(choices, entity.options, nullptr, "select_option", "option", entity.state);
      break;
    case KIND_LIGHT:
      lightChoices(entity, choices);
      break;
    case KIND_COVER:
      coverChoices(entity, choices);
      break;
    case KIND_CLIMATE:
      climateChoices(entity, choices);
      break;
    default:
      break;
  }
  return choices;
}

bool HaDashboardModel::choiceIsCurrent(const size_t view, const size_t row, const HaChoice& choice) const {
  const auto sameCall = [&choice](const HaChoice& other) {
    return strcmp(other.service, choice.service) == 0 && other.dataValue == choice.dataValue &&
           (other.dataKey == choice.dataKey ||
            (other.dataKey && choice.dataKey && strcmp(other.dataKey, choice.dataKey) == 0));
  };
  for (const HaChoice& other : rowChoices(view, row)) {
    if (sameCall(other)) return other.current;
  }
  return false;
}

void setChoice(HaServiceCall& call, const HaChoice& choice) {
  call.service = choice.service;
  call.dataKey = choice.dataKey ? choice.dataKey : "";
  call.dataValue = choice.dataValue;
  call.dataNumeric = choice.numeric;
}

}  // namespace ha

#endif  // CROSSPOINT_HA_DASHBOARD
