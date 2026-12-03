#pragma once
// Transport adapter for the existing MeshMqtt.cpp. ESP firmware still uses
// ESP-IDF's SDK. Linux maps its small used subset to libmosquitto.
#include <cstdint>
using esp_event_base_t=const char*;
enum esp_mqtt_event_id_t { MQTT_EVENT_ANY=-1, MQTT_EVENT_CONNECTED, MQTT_EVENT_DISCONNECTED, MQTT_EVENT_DATA };
struct esp_mqtt_event_t {
  const char* topic=nullptr; int topic_len=0;
  const char* data=nullptr; int data_len=0;
  int total_data_len=0, current_data_offset=0;
  bool retain=false;
};
using esp_mqtt_event_handle_t=esp_mqtt_event_t*;
struct esp_mqtt_client_config_t {
  struct { struct { const char* uri=nullptr; } address; } broker;
  struct { const char* client_id=nullptr; const char* username=nullptr;
    struct { const char* password=nullptr; } authentication; } credentials;
  struct { struct { const char* topic=nullptr; const char* msg=nullptr; int qos=0; int retain=0; } last_will;
    int keepalive=30; } session;
  struct { int reconnect_timeout_ms=10000; } network;
  struct { int size=2048; } buffer;
};
struct LinuxMqttClient;
using esp_mqtt_client_handle_t=LinuxMqttClient*;
using LinuxMqttCallback=void(*)(void*,esp_event_base_t,int32_t,void*);
esp_mqtt_client_handle_t esp_mqtt_client_init(const esp_mqtt_client_config_t*);
void esp_mqtt_client_register_event(esp_mqtt_client_handle_t,int,LinuxMqttCallback,void*);
int esp_mqtt_client_start(esp_mqtt_client_handle_t);
void esp_mqtt_client_stop(esp_mqtt_client_handle_t);
void esp_mqtt_client_destroy(esp_mqtt_client_handle_t);
int esp_mqtt_client_publish(esp_mqtt_client_handle_t,const char*,const char*,int,int,int);
int esp_mqtt_client_subscribe_single(esp_mqtt_client_handle_t,const char*,int);
