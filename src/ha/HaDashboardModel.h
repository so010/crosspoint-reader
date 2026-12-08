#pragma once

#include <ArduinoJson.h>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace ha {

// One list row: an entity, or a group heading when entityId is empty.
struct HaRow {
  std::string entityId;
  // The card's name override for an entity, or the heading text.
  std::string name;
};

struct HaView {
  std::string title;
  std::vector<HaRow> rows;
};

struct HaEntityState {
  std::string state;
  std::string unit;
  std::string friendlyName;
  // The choices of a select or input_select entity; empty for other domains.
  std::vector<std::string> options;
  // supported_features of a cover or climate entity.
  uint32_t features = 0;
  // Light: brightness 0-255, or -1 when not reported (off, or not dimmable).
  int16_t brightness = -1;
  // Cover: current_position 0-100, or -1.
  int8_t position = -1;
  // Light: one of its supported_color_modes has a brightness.
  bool dimmable = false;
  // Climate, NaN when not reported.
  float targetTemperature = NAN;
  float minTemperature = NAN;
  float maxTemperature = NAN;
  float temperatureStep = NAN;
  std::vector<std::string> hvacModes;
  std::vector<std::string> presetModes;
  std::string presetMode;
};

enum class ConfigResult { Ok, Strategy, NoEntities };

// What Confirm on a row does, from the entity's domain, state and features.
enum class RowAction : uint8_t {
  None,    // a heading, a sensor, or an entity without a usable state
  Toggle,  // light without brightness, switch, input_boolean, fan that is on or off
  Press,   // script, scene, button, input_button
  Choose,  // select, dimmable light, cover, climate: pick from rowChoices
};

// One Home Assistant service call for one entity, such as light.turn_off.
struct HaServiceCall {
  std::string domain;
  std::string service;
  std::string entityId;
  // Sent as service_data.<dataKey> when dataKey is not empty.
  std::string dataKey;
  std::string dataValue;
  // dataValue is a number written by the model, sent without quotes.
  bool dataNumeric = false;
};

// One entry of a Choose row's list, such as a select option, a brightness
// level or a climate mode.
struct HaChoice {
  std::string label;
  // A section heading shown above this entry, or nullptr.
  const char* heading = nullptr;
  const char* service = "";
  // The service_data key, or nullptr for none.
  const char* dataKey = nullptr;
  std::string dataValue;
  bool numeric = false;
  // Shown bold, with the cursor on the first: what the entity is set to, or
  // the nearest level or temperature.
  bool marked = false;
  // What the entity is set to exactly: choosing it sends nothing.
  bool current = false;
};

// Sets call's service and service_data from choice; call already names the entity.
void setChoice(HaServiceCall& call, const HaChoice& choice);

// What a view shows: rows taken from a Lovelace config (badges, then cards in
// order, one row per entity per view) plus the latest subscribe_entities state.
// Only the main task touches it.
class HaDashboardModel {
 public:
  ConfigResult loadConfig(JsonVariantConst config);
  // Applies a subscribe_entities event: "a" adds, "c" changes, "r" removes.
  // Returns true when a kept state or attribute changed.
  bool applyEvent(JsonVariantConst event);
  void clearStates() { states.clear(); }

  const std::vector<HaView>& views() const { return viewList; }
  // Every entity of every view, without repeats, in dashboard order.
  std::vector<std::string> entityIds() const;

  // Card name, else the friendly name without the words its group shares.
  std::string rowLabel(size_t view, size_t row) const;
  std::string rowValue(size_t view, size_t row) const;
  // The entity's on/off state when it is a switch-like entity that is on or off.
  bool rowSwitch(size_t view, size_t row, bool& on) const;
  RowAction rowAction(size_t view, size_t row) const;
  // The call Confirm makes on a row. A toggle sends turn_off when the screen
  // shows it on (shownOn) and turn_on otherwise, so the user gets what they
  // saw, and a repeated press cannot undo itself. For a Choose row, only the
  // domain and entity: setChoice adds the rest. False for a row without an
  // action.
  bool rowCall(size_t view, size_t row, bool shownOn, HaServiceCall& call) const;
  // The list Confirm opens on a Choose row; empty for other rows.
  std::vector<HaChoice> rowChoices(size_t view, size_t row) const;
  // True when choice is what the row's entity is set to now.
  bool choiceIsCurrent(size_t view, size_t row, const HaChoice& choice) const;

 private:
  const HaEntityState* stateOf(const std::string& entityId) const;
  std::string friendlyName(const HaRow& row) const;
  size_t sharedPrefixLength(size_t view, size_t row) const;

  std::vector<HaView> viewList;
  std::map<std::string, HaEntityState> states;
};

}  // namespace ha
