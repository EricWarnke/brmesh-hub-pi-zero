#pragma once
#include <ArduinoJson.h>
#include <Arduino.h>

namespace MeshScenes {
constexpr unsigned slots = 12;
void begin();
void loop();
void noteGroupOffSent(uint8_t group);
bool releaseStoppingGroup(uint8_t group);
void writeList(JsonArray out);
const char* name(unsigned slot);
bool runnable(unsigned slot);
const char* save(unsigned slot, JsonObjectConst in);
const char* erase(unsigned slot);
const char* preview(JsonObjectConst in);
const char* run(unsigned slot);
const char* stop();
void writeActive(JsonObject out);
uint32_t revision();
}
