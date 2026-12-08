#include <gtest/gtest.h>

#include <algorithm>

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
  EXPECT_TRUE(call.dataKey.empty());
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
  EXPECT_EQ(model.rowAction(0, 7), RowAction::Choose);
  EXPECT_EQ(model.rowAction(0, 8), RowAction::Choose);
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
  EXPECT_EQ(callOf(model, 7), "select.");  // Choose: setChoice adds the service
  EXPECT_EQ(callOf(model, 8), "input_select.");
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

namespace {

// "label" for each choice, with "*" after the marked (bold) ones and "[heading]" before a section.
std::string choiceList(const ha::HaDashboardModel& model, const size_t row) {
  std::string text;
  for (const ha::HaChoice& choice : model.rowChoices(0, row)) {
    if (!text.empty()) text += " ";
    if (choice.heading) text += std::string("[") + choice.heading + "] ";
    text += choice.label;
    if (choice.marked) text += "*";
  }
  return text;
}

// The call for the choice labeled label, as domain.service key=value.
std::string choiceCall(const ha::HaDashboardModel& model, const size_t row, const std::string& label) {
  for (const ha::HaChoice& choice : model.rowChoices(0, row)) {
    if (choice.label != label) continue;
    ha::HaServiceCall call;
    EXPECT_TRUE(model.rowCall(0, row, false, call));
    ha::setChoice(call, choice);
    std::string text = call.domain + "." + call.service;
    if (!call.dataKey.empty()) text += " " + call.dataKey + "=" + (call.dataNumeric ? "" : "'") + call.dataValue;
    return text;
  }
  return "none";
}

bool apply(ha::HaDashboardModel& model, const char* event) {
  return model.applyEvent(parse(event).as<JsonVariantConst>());
}

}  // namespace

TEST(HaDashboardModel, OptionsFollowAddsChangesAndRemoves) {
  auto model = actionModel();
  EXPECT_EQ(choiceList(model, 7), "Standby Brew* Steam");
  EXPECT_EQ(choiceCall(model, 7, "Steam"), "select.select_option option='Steam");
  EXPECT_TRUE(model.rowChoices(0, 10).empty());  // only select domains keep options

  EXPECT_TRUE(apply(model, R"({"c": {"select.mode": {"+": {"s": "Steam", "a": {"options": ["Brew", "Steam"]}}}}})"));
  EXPECT_EQ(choiceList(model, 7), "Brew Steam*");

  // The same options again are no change.
  EXPECT_FALSE(apply(model, R"({"c": {"select.mode": {"+": {"a": {"options": ["Brew", "Steam"]}}}}})"));

  EXPECT_TRUE(apply(model, R"({"c": {"select.mode": {"-": {"a": ["options"]}}}})"));
  EXPECT_TRUE(model.rowChoices(0, 7).empty());
  EXPECT_EQ(model.rowAction(0, 7), ha::RowAction::None);
}

namespace {

constexpr const char* CONTROLS_CONFIG = R"({"views": [{"cards": [{"type": "entities", "entities": [
  "light.lamp", "light.plain", "cover.blind", "cover.door", "climate.room", "climate.cable", "climate.wide",
  "climate.none"
]}]}]})";

constexpr const char* CONTROL_STATES = R"({"a": {
  "light.lamp": {"s": "on", "a": {"supported_color_modes": ["color_temp", "xy"], "brightness": 102}},
  "light.plain": {"s": "off", "a": {"supported_color_modes": ["onoff"]}},
  "cover.blind": {"s": "open", "a": {"supported_features": 15, "current_position": 50}},
  "cover.door": {"s": "closed", "a": {"supported_features": 3}},
  "climate.room": {"s": "heat", "a": {"supported_features": 401, "hvac_modes": ["heat", "off"],
    "preset_modes": ["none", "away"], "preset_mode": "away", "min_temp": 14.0, "max_temp": 16.0,
    "target_temp_step": 0.1, "temperature": 15.0, "current_temperature": 20.0}},
  "climate.cable": {"s": "heat", "a": {"supported_features": 385, "hvac_modes": ["heat", "off"],
    "min_temp": -5.0, "max_temp": -1.0, "target_temp_step": 0.1, "temperature": -3.0}},
  "climate.wide": {"s": "off", "a": {"supported_features": 3, "hvac_modes": ["auto", "heat"],
    "min_temp": 5, "max_temp": 35, "target_temp_step": 0.5, "temperature": null}},
  "climate.none": {"s": "off", "a": {"supported_features": 0}}
}})";

ha::HaDashboardModel controlModel() {
  ha::HaDashboardModel model;
  EXPECT_EQ(model.loadConfig(parse(CONTROLS_CONFIG).as<JsonVariantConst>()), ha::ConfigResult::Ok);
  EXPECT_TRUE(apply(model, CONTROL_STATES));
  return model;
}

}  // namespace

TEST(HaDashboardModel, DimmableLightsChooseALevel) {
  auto model = controlModel();
  using ha::RowAction;
  EXPECT_EQ(model.rowAction(0, 0), RowAction::Choose);
  EXPECT_EQ(model.rowAction(0, 1), RowAction::Toggle);  // on/off only
  bool on = false;
  EXPECT_FALSE(model.rowSwitch(0, 0, on));  // the level shows instead of a switch
  // 102 of 255 is 40 %.
  EXPECT_EQ(model.rowValue(0, 0), "40%");
  EXPECT_EQ(choiceList(model, 0), "Off On 10% 20% 30% 40%* 50% 60% 70% 80% 90% 100%");
  EXPECT_EQ(choiceCall(model, 0, "Off"), "light.turn_off");
  EXPECT_EQ(choiceCall(model, 0, "On"), "light.turn_on");
  EXPECT_EQ(choiceCall(model, 0, "70%"), "light.turn_on brightness_pct=70");
  // 102 is exactly what 40% sets; "On" changes nothing on a light that is on.
  const auto lamp = model.rowChoices(0, 0);
  EXPECT_TRUE(lamp[5].current);
  EXPECT_TRUE(lamp[1].current);
  EXPECT_FALSE(lamp[1].marked);

  // Home Assistant sets 30% as 76 (76.5 rounded half to even); 77 counts too.
  EXPECT_TRUE(apply(model, R"({"c": {"light.lamp": {"+": {"a": {"brightness": 76}}}}})"));
  EXPECT_TRUE(model.rowChoices(0, 0)[4].current);
  EXPECT_TRUE(apply(model, R"({"c": {"light.lamp": {"+": {"a": {"brightness": 77}}}}})"));
  EXPECT_TRUE(model.rowChoices(0, 0)[4].current);
  EXPECT_FALSE(model.rowChoices(0, 0)[3].current);

  // 112 shows 44%: 40% is marked, but choosing it still sends.
  EXPECT_TRUE(apply(model, R"({"c": {"light.lamp": {"+": {"a": {"brightness": 112}}}}})"));
  EXPECT_EQ(model.rowValue(0, 0), "44%");
  EXPECT_TRUE(model.rowChoices(0, 0)[5].marked);
  EXPECT_FALSE(model.rowChoices(0, 0)[5].current);

  // Turning off reports brightness null; very dim is "On" rather than a listed level.
  EXPECT_TRUE(apply(model, R"({"c": {"light.lamp": {"+": {"s": "off", "a": {"brightness": null}}}}})"));
  EXPECT_EQ(model.rowValue(0, 0), "off");
  EXPECT_EQ(choiceList(model, 0), "Off* On 10% 20% 30% 40% 50% 60% 70% 80% 90% 100%");
  EXPECT_TRUE(apply(model, R"({"c": {"light.lamp": {"+": {"s": "on", "a": {"brightness": 3}}}}})"));
  EXPECT_EQ(model.rowValue(0, 0), "1%");
  EXPECT_EQ(choiceList(model, 0), "Off On* 10% 20% 30% 40% 50% 60% 70% 80% 90% 100%");

  // Losing the brightness modes makes it a plain switch again.
  EXPECT_TRUE(apply(model, R"({"c": {"light.lamp": {"-": {"a": ["supported_color_modes"]}}}})"));
  EXPECT_EQ(model.rowAction(0, 0), RowAction::Toggle);
}

TEST(HaDashboardModel, CoversListWhatTheirFeaturesAllow) {
  auto model = controlModel();
  EXPECT_EQ(model.rowValue(0, 2), "open 50%");
  EXPECT_EQ(choiceList(model, 2), "Open Close Stop [Position] 25% 50%* 75%");
  EXPECT_EQ(choiceCall(model, 2, "Stop"), "cover.stop_cover");
  EXPECT_EQ(choiceCall(model, 2, "75%"), "cover.set_cover_position position=75");
  EXPECT_EQ(model.rowValue(0, 3), "closed");
  EXPECT_EQ(choiceList(model, 3), "Open Close*");

  EXPECT_TRUE(apply(model, R"({"c": {"cover.blind": {"+": {"s": "closed", "a": {"current_position": 0}}}}})"));
  EXPECT_EQ(model.rowValue(0, 2), "closed");
  EXPECT_EQ(choiceList(model, 2), "Open Close* Stop [Position] 25% 50% 75%");
}

TEST(HaDashboardModel, ClimateListsTemperaturesModesAndPresets) {
  auto model = controlModel();
  using ha::RowAction;
  EXPECT_EQ(model.rowValue(0, 4), "heat 15°");
  // A 0.1 step over 2 degrees fits the list as it is.
  const auto room = model.rowChoices(0, 4);
  ASSERT_EQ(room.size(), 21u + 2 + 2);
  EXPECT_STREQ(room[0].heading, "Temperature");
  EXPECT_EQ(room[0].label, "14°");
  EXPECT_EQ(room[1].label, "14.1°");
  EXPECT_TRUE(room[10].marked);
  EXPECT_TRUE(room[10].current);
  EXPECT_EQ(room[10].label, "15°");
  EXPECT_EQ(room[20].label, "16°");
  EXPECT_STREQ(room[21].heading, "Mode");
  EXPECT_TRUE(room[21].current);
  EXPECT_STREQ(room[23].heading, "Preset");
  EXPECT_TRUE(room[24].current);
  EXPECT_EQ(choiceCall(model, 4, "15.5°"), "climate.set_temperature temperature=15.5");
  EXPECT_EQ(choiceCall(model, 4, "off"), "climate.set_hvac_mode hvac_mode='off");
  EXPECT_EQ(choiceCall(model, 4, "none"), "climate.set_preset_mode preset_mode='none");

  // -5 to -1 in tenths is 41 entries: half degrees instead. Without the preset feature, no presets.
  EXPECT_EQ(choiceList(model, 5), "[Temperature] -5° -4.5° -4° -3.5° -3°* -2.5° -2° -1.5° -1° [Mode] heat* off");
  EXPECT_EQ(model.rowValue(0, 5), "heat -3°");

  // 5 to 35 in halves is 61 entries: whole degrees instead. Off shows no target.
  const auto wide = model.rowChoices(0, 6);
  ASSERT_EQ(wide.size(), 31u + 2);
  EXPECT_EQ(wide[1].label, "6°");
  EXPECT_FALSE(wide[1].marked);
  EXPECT_EQ(model.rowValue(0, 6), "off");

  EXPECT_EQ(model.rowAction(0, 7), RowAction::None);

  // A diff that changes the target moves the current entry.
  EXPECT_TRUE(apply(model, R"({"c": {"climate.room": {"+": {"a": {"temperature": 14.5}}}}})"));
  EXPECT_EQ(model.rowValue(0, 4), "heat 14.5°");
  EXPECT_TRUE(model.rowChoices(0, 4)[5].current);

  // Between entries: the nearest is marked, but choosing it still sends.
  EXPECT_TRUE(apply(model, R"({"c": {"climate.room": {"+": {"a": {"temperature": 14.53}}}}})"));
  EXPECT_TRUE(model.rowChoices(0, 4)[5].marked);
  EXPECT_FALSE(model.rowChoices(0, 4)[5].current);
  // current_temperature is not kept: a change there is no change.
  EXPECT_FALSE(apply(model, R"({"c": {"climate.room": {"+": {"a": {"current_temperature": 19.5}}}}})"));
}

TEST(HaDashboardModel, ChoosingWhatIsSetNowIsCurrent) {
  const auto model = controlModel();
  const auto choices = model.rowChoices(0, 2);
  const auto find = [&choices](const char* label) {
    return *std::find_if(choices.begin(), choices.end(), [label](const ha::HaChoice& c) { return c.label == label; });
  };
  EXPECT_TRUE(model.choiceIsCurrent(0, 2, find("50%")));
  EXPECT_FALSE(model.choiceIsCurrent(0, 2, find("75%")));
  EXPECT_FALSE(model.choiceIsCurrent(0, 2, find("Stop")));
  // A choice for another entity kind is not found, so not current.
  EXPECT_FALSE(model.choiceIsCurrent(0, 3, find("50%")));
}

TEST(HaDashboardModel, CoarseTemperatureListsUseWholeSteps) {
  ha::HaDashboardModel model;
  ASSERT_EQ(model.loadConfig(parse(R"({"views": [{"cards": [{"type": "entities", "entities": ["climate.trv"]}]}]})")
                                 .as<JsonVariantConst>()),
            ha::ConfigResult::Ok);
  // 4.5 to 30.5 in halves is 53 entries: whole degrees from 5, not 4.5, 5.5, ...
  EXPECT_TRUE(apply(model, R"({"a": {"climate.trv": {"s": "heat", "a": {"supported_features": 1,
    "min_temp": 4.5, "max_temp": 30.5, "target_temp_step": 0.5, "temperature": 21.5}}}})"));
  const auto choices = model.rowChoices(0, 0);
  ASSERT_EQ(choices.size(), 26u);
  EXPECT_EQ(choices.front().label, "5°");
  EXPECT_EQ(choices.back().label, "30°");
  // 21.5 is between 21 and 22: one of them is marked, and neither is current.
  const auto marked = std::count_if(choices.begin(), choices.end(), [](const ha::HaChoice& c) { return c.marked; });
  EXPECT_EQ(marked, 1);
  EXPECT_TRUE(choices[16].marked || choices[17].marked);
  EXPECT_TRUE(std::none_of(choices.begin(), choices.end(), [](const ha::HaChoice& c) { return c.current; }));
}
