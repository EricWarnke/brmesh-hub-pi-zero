#pragma once

#include <ArduinoJson.h>
#include <cstring>

#include "MeshHub.h"

// The same validation and queue semantics for REST and MQTT.
namespace GroupEffectJson {

inline int groupNumber(const String& id) {
  if (!id.length() || id.length() > 3) return 0;
  for (char c : id)
    if (c < '0' || c > '9') return 0;
  const int group = id.toInt();
  return group >= 1 && group <= fastcon::kMaxUserGroup ? group : 0;
}

struct Result {
  const char* error = nullptr;
  bool badRequest = true;
};

inline Result enqueue(uint8_t group, JsonObjectConst in) {
  const char* mode = in["mode"] | "";
  if (strcmp(mode, "off") == 0) {
    if (in.size() != 1) return {"Off requires only mode."};
    if (!MeshHub::stopGroupEffect(group)) return {"Cannot queue group off.", false};
    return {};
  }
  MeshHub::GroupEffect effect;
  effect.flash = strcmp(mode, "flash") == 0;
  if (!effect.flash && strcmp(mode, "fade") != 0) return {"Mode must be fade, flash or off."};
  bool hasSpeed = false;
  for (JsonPairConst p : in) {
    const char* key = p.key().c_str();
    if (strcmp(key, "speed") == 0) hasSpeed = true;
    else if (strcmp(key, "mode") && strcmp(key, "steps")) return {"Unknown effect field."};
  }
  if (hasSpeed) {
    if (!in["speed"].is<int>()) return {"Speed must be an integer from 1-100."};
    const int speed = in["speed"].as<int>();
    if (speed < 1 || speed > 100) return {"Speed must be 1-100."};
    effect.speed = speed;
  }
  const auto steps = in["steps"].as<JsonArrayConst>();
  if (steps.size() < 1 || steps.size() > fastcon::kMaxEffectSteps)
    return {"Supply 1-9 colour steps."};
  for (JsonVariantConst v : steps) {
    if (!v.is<int>() || v.as<int>() < 0 || v.as<int>() > fastcon::kMaxEffectColour)
      return {"Each colour step must be an integer from 0-31."};
    effect.steps[effect.count++] = v.as<uint8_t>();
  }
  if (!MeshHub::startGroupEffect(group, effect)) return {"Cannot queue group effect.", false};
  return {};
}

}  // namespace GroupEffectJson
