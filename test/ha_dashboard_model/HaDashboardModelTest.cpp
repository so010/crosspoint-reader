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
