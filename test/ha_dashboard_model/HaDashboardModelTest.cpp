#include <gtest/gtest.h>

#include "ha/HaDashboardModel.h"

namespace {

// A sections view with badges, a heading, tiles, a graph and a duplicate entity.
constexpr const char* SECTIONS_CONFIG = R"({
  "views": [{
    "type": "sections",
    "sections": [{
      "type": "grid",
      "cards": [
        {"type": "heading", "heading": "Machine"},
        {"type": "tile", "entity": "sensor.espresso_mode"},
        {"type": "tile", "entity": "select.espresso_mode", "features": [{"type": "select-options"}]},
        {"type": "tile", "entity": "light.kitchen", "name": "Kitchen"},
        {"type": "statistics-graph", "entities": ["sensor.espresso_weight"]},
        {"type": "heading", "heading": "Empty"}
      ]
    }],
    "badges": [
      {"type": "entity", "entity": "sensor.espresso_temperature"},
      {"type": "entity", "entity": "sensor.espresso_pressure"},
      {"type": "entity", "entity": "sensor.espresso_flow"}
    ]
  }]
})";

constexpr const char* INITIAL_STATES = R"({"a": {
  "sensor.espresso_temperature": {"s": "94.0", "a": {"unit_of_measurement": "°C", "friendly_name": "Espresso machine Current Temperature"}},
  "sensor.espresso_pressure": {"s": "0.0", "a": {"unit_of_measurement": "bar", "friendly_name": "Espresso machine Current Pressure"}},
  "sensor.espresso_flow": {"s": "0.0", "a": {"unit_of_measurement": "mL/s", "friendly_name": "Espresso machine Pump Flow"}},
  "sensor.espresso_mode": {"s": "Brew", "a": {"friendly_name": "Espresso machine Mode"}},
  "select.espresso_mode": {"s": "Brew", "a": {"friendly_name": "Espresso machine Mode select"}},
  "light.kitchen": {"s": "on", "a": {"friendly_name": "Kitchen light"}},
  "sensor.espresso_weight": {"s": "unknown", "a": {"unit_of_measurement": "g", "friendly_name": "Espresso machine Weight"}}
}})";

JsonDocument parse(const char* text) {
  JsonDocument doc;
  EXPECT_EQ(deserializeJson(doc, text), DeserializationError::Ok);
  return doc;
}

ha::HaDashboardModel loadedModel() {
  ha::HaDashboardModel model;
  EXPECT_EQ(model.loadConfig(parse(SECTIONS_CONFIG).as<JsonVariantConst>()), ha::ConfigResult::Ok);
  EXPECT_TRUE(model.applyEvent(parse(INITIAL_STATES).as<JsonVariantConst>()));
  return model;
}

}  // namespace

TEST(HaDashboardModel, RowsFollowBadgesThenCardsWithoutEmptyHeadings) {
  const auto model = loadedModel();
  ASSERT_EQ(model.views().size(), 1u);
  const auto& rows = model.views()[0].rows;
  ASSERT_EQ(rows.size(), 8u);
  EXPECT_EQ(rows[0].entityId, "sensor.espresso_temperature");
  EXPECT_EQ(rows[1].entityId, "sensor.espresso_pressure");
  EXPECT_TRUE(rows[3].entityId.empty());
  EXPECT_EQ(rows[3].name, "Machine");
  EXPECT_EQ(rows[4].entityId, "sensor.espresso_mode");
  EXPECT_EQ(rows[7].entityId, "sensor.espresso_weight");
  EXPECT_EQ(model.entityIds().size(), 7u);
}

TEST(HaDashboardModel, LabelsDropTheWordsTheirGroupShares) {
  const auto model = loadedModel();
  EXPECT_EQ(model.rowLabel(0, 0), "Current Temperature");
  EXPECT_EQ(model.rowLabel(0, 2), "Pump Flow");
  EXPECT_EQ(model.rowLabel(0, 3), "Machine");
  // The row with a card name is left out of the shared words.
  EXPECT_EQ(model.rowLabel(0, 4), "Mode");
  EXPECT_EQ(model.rowLabel(0, 5), "Mode select");
  EXPECT_EQ(model.rowLabel(0, 6), "Kitchen");
  EXPECT_EQ(model.rowLabel(0, 7), "Weight");
}

TEST(HaDashboardModel, ValuesCarryUnitsAndSwitchState) {
  const auto model = loadedModel();
  EXPECT_EQ(model.rowValue(0, 0), "94.0 °C");
  EXPECT_EQ(model.rowValue(0, 4), "Brew");
  EXPECT_EQ(model.rowValue(0, 7), "--");
  bool on = false;
  EXPECT_TRUE(model.rowSwitch(0, 6, on));
  EXPECT_TRUE(on);
  EXPECT_FALSE(model.rowSwitch(0, 4, on));
}

TEST(HaDashboardModel, ChangesUpdateStateAndIgnoreUnchangedValues) {
  auto model = loadedModel();
  EXPECT_TRUE(model.applyEvent(
      parse(R"({"c": {"sensor.espresso_temperature": {"+": {"s": "93.9", "lc": 1.0}}}})").as<JsonVariantConst>()));
  EXPECT_EQ(model.rowValue(0, 0), "93.9 °C");
  EXPECT_FALSE(model.applyEvent(
      parse(R"({"c": {"sensor.espresso_temperature": {"+": {"s": "93.9"}}}})").as<JsonVariantConst>()));
  EXPECT_TRUE(model.applyEvent(
      parse(R"({"c": {"sensor.espresso_pressure": {"-": {"a": ["unit_of_measurement"]}}}})").as<JsonVariantConst>()));
  EXPECT_EQ(model.rowValue(0, 1), "0.0");
  EXPECT_TRUE(model.applyEvent(parse(R"({"r": ["light.kitchen"]})").as<JsonVariantConst>()));
  EXPECT_EQ(model.rowValue(0, 6), "...");
}

TEST(HaDashboardModel, MissingStatesShowEntityIdAndPlaceholder) {
  ha::HaDashboardModel model;
  ASSERT_EQ(model.loadConfig(parse(SECTIONS_CONFIG).as<JsonVariantConst>()), ha::ConfigResult::Ok);
  EXPECT_EQ(model.rowLabel(0, 0), "sensor.espresso_temperature");
  EXPECT_EQ(model.rowValue(0, 0), "...");
}

TEST(HaDashboardModel, MasonryCardsStacksAndEntityLists) {
  ha::HaDashboardModel model;
  const auto config = parse(R"({"views": [
    {"title": "Living", "cards": [
      {"type": "entities", "title": "Lights", "entities": [
        "light.a", {"entity": "switch.b", "name": "Fan plug"}, {"type": "section", "label": "Covers"}, "cover.c"]},
      {"type": "vertical-stack", "cards": [{"type": "conditional", "conditions": [{"entity": "sun.sun"}],
        "card": {"type": "button", "entity": "script.d"}}]}
    ]},
    {"title": "Empty", "cards": [{"type": "markdown", "content": "hi"}]}
  ]})");
  ASSERT_EQ(model.loadConfig(config.as<JsonVariantConst>()), ha::ConfigResult::Ok);
  ASSERT_EQ(model.views().size(), 1u);
  EXPECT_EQ(model.views()[0].title, "Living");
  const auto& rows = model.views()[0].rows;
  ASSERT_EQ(rows.size(), 6u);
  EXPECT_EQ(rows[0].name, "Lights");
  EXPECT_EQ(rows[2].name, "Fan plug");
  EXPECT_EQ(rows[3].name, "Covers");
  EXPECT_EQ(rows[5].entityId, "script.d");
}

TEST(HaDashboardModel, StrategyAndEmptyDashboards) {
  ha::HaDashboardModel model;
  EXPECT_EQ(model.loadConfig(parse(R"({"strategy": {"type": "original-states"}})").as<JsonVariantConst>()),
            ha::ConfigResult::Strategy);
  EXPECT_EQ(model.loadConfig(parse(R"({"views": [{"cards": []}]})").as<JsonVariantConst>()),
            ha::ConfigResult::NoEntities);
}

namespace {

constexpr const char* ACTIONS_CONFIG = R"({"views": [{"cards": [{"type": "entities", "entities": [
  "light.desk", "switch.kettle", "fan.hood", "script.descale", "scene.evening", "button.restart",
  "input_button.ring", "select.mode", "input_select.profile", "select.empty", "sensor.temperature"
]}]}]})";

constexpr const char* ACTION_STATES = R"({"a": {
  "light.desk": {"s": "on", "a": {"friendly_name": "Desk"}},
  "switch.kettle": {"s": "off", "a": {"friendly_name": "Kettle"}},
  "fan.hood": {"s": "unavailable", "a": {"friendly_name": "Hood"}},
  "script.descale": {"s": "off", "a": {"friendly_name": "Descale"}},
  "scene.evening": {"s": "2026-12-08T18:00:00+00:00", "a": {"friendly_name": "Evening"}},
  "button.restart": {"s": "unknown", "a": {"friendly_name": "Restart"}},
  "input_button.ring": {"s": "2026-12-08T18:00:00+00:00", "a": {"friendly_name": "Ring"}},
  "select.mode": {"s": "Brew", "a": {"friendly_name": "Mode", "options": ["Standby", "Brew", "Steam"]}},
  "input_select.profile": {"s": "A", "a": {"friendly_name": "Profile", "options": ["A", "B"]}},
  "select.empty": {"s": "x", "a": {"friendly_name": "Empty"}},
  "sensor.temperature": {"s": "21", "a": {"friendly_name": "Temperature", "options": ["ignored"]}}
}})";

ha::HaDashboardModel actionModel() {
  ha::HaDashboardModel model;
  EXPECT_EQ(model.loadConfig(parse(ACTIONS_CONFIG).as<JsonVariantConst>()), ha::ConfigResult::Ok);
  EXPECT_TRUE(model.applyEvent(parse(ACTION_STATES).as<JsonVariantConst>()));
  return model;
}

// shownOn: what the screen shows for the row, as the activity passes it.
std::string callOf(const ha::HaDashboardModel& model, const size_t row, const bool shownOn = false) {
  ha::HaServiceCall call;
  if (!model.rowCall(0, row, shownOn, call)) return "none";
  EXPECT_EQ(call.entityId, model.views()[0].rows[row].entityId);
  EXPECT_TRUE(call.option.empty());
  return call.domain + "." + call.service;
}

}  // namespace

TEST(HaDashboardModel, ActionsFollowTheDomainAndState) {
  const auto model = actionModel();
  using ha::RowAction;
  EXPECT_EQ(model.rowAction(0, 0), RowAction::Toggle);
  EXPECT_EQ(model.rowAction(0, 1), RowAction::Toggle);
  EXPECT_EQ(model.rowAction(0, 2), RowAction::None);  // unavailable
  EXPECT_EQ(model.rowAction(0, 3), RowAction::Press);
  EXPECT_EQ(model.rowAction(0, 4), RowAction::Press);
  EXPECT_EQ(model.rowAction(0, 5), RowAction::Press);  // never pressed: state unknown
  EXPECT_EQ(model.rowAction(0, 6), RowAction::Press);
  EXPECT_EQ(model.rowAction(0, 7), RowAction::Select);
  EXPECT_EQ(model.rowAction(0, 8), RowAction::Select);
  EXPECT_EQ(model.rowAction(0, 9), RowAction::None);  // no options
  EXPECT_EQ(model.rowAction(0, 10), RowAction::None);

  // Explicit on/off from the shown state, so a second press repeats rather than undoes.
  EXPECT_EQ(callOf(model, 0, true), "light.turn_off");
  EXPECT_EQ(callOf(model, 1, false), "switch.turn_on");
  // The screen can lag the model by up to 5 s: the shown state decides.
  EXPECT_EQ(callOf(model, 0, false), "light.turn_on");
  EXPECT_EQ(callOf(model, 1, true), "switch.turn_off");
  EXPECT_EQ(callOf(model, 2), "none");
  EXPECT_EQ(callOf(model, 3), "script.turn_on");
  EXPECT_EQ(callOf(model, 4), "scene.turn_on");
  EXPECT_EQ(callOf(model, 5), "button.press");
  EXPECT_EQ(callOf(model, 6), "input_button.press");
  EXPECT_EQ(callOf(model, 7), "select.select_option");
  EXPECT_EQ(callOf(model, 8), "input_select.select_option");
  EXPECT_EQ(callOf(model, 10), "none");
}

TEST(HaDashboardModel, PressRowsShowWhatConfirmDoes) {
  const auto model = actionModel();
  EXPECT_EQ(model.rowValue(0, 2), "unavailable");
  EXPECT_EQ(model.rowValue(0, 3), "Run");
  EXPECT_EQ(model.rowValue(0, 4), "Activate");
  EXPECT_EQ(model.rowValue(0, 5), "Press");
  EXPECT_EQ(model.rowValue(0, 6), "Press");
  EXPECT_EQ(model.rowValue(0, 7), "Brew");

  auto running = actionModel();
  EXPECT_TRUE(running.applyEvent(parse(R"({"c": {"script.descale": {"+": {"s": "on"}}}})").as<JsonVariantConst>()));
  EXPECT_EQ(running.rowValue(0, 3), "Running");
}

TEST(HaDashboardModel, OptionsFollowAddsChangesAndRemoves) {
  auto model = actionModel();
  EXPECT_EQ(model.rowOptions(0, 7), (std::vector<std::string>{"Standby", "Brew", "Steam"}));
  EXPECT_EQ(model.rowState(0, 7), "Brew");
  EXPECT_TRUE(model.rowOptions(0, 10).empty());  // only select domains keep options

  EXPECT_TRUE(
      model.applyEvent(parse(R"({"c": {"select.mode": {"+": {"s": "Steam", "a": {"options": ["Brew", "Steam"]}}}}})")
                           .as<JsonVariantConst>()));
  EXPECT_EQ(model.rowOptions(0, 7), (std::vector<std::string>{"Brew", "Steam"}));
  EXPECT_EQ(model.rowState(0, 7), "Steam");

  // The same options again are no change.
  EXPECT_FALSE(model.applyEvent(
      parse(R"({"c": {"select.mode": {"+": {"a": {"options": ["Brew", "Steam"]}}}}})").as<JsonVariantConst>()));

  EXPECT_TRUE(model.applyEvent(parse(R"({"c": {"select.mode": {"-": {"a": ["options"]}}}})").as<JsonVariantConst>()));
  EXPECT_TRUE(model.rowOptions(0, 7).empty());
  EXPECT_EQ(model.rowAction(0, 7), ha::RowAction::None);
}
