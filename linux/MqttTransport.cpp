#include <LinuxWake.h>
#include <mqtt_client.h>
#include <mosquitto.h>
#include <cstring>
#include <string>

struct LinuxMqttClient {
  mosquitto* m=nullptr;
  std::string host;
  int port=0, keepalive=30;
  bool started=false;
  LinuxMqttCallback callback=nullptr;
  void* user=nullptr;
  void emit(esp_mqtt_event_id_t id,esp_mqtt_event_t data={}) {
    if(callback) callback(user,nullptr,id,&data);
    LinuxWake::notify();  // the main loop handles MQTT events
  }
};
esp_mqtt_client_handle_t esp_mqtt_client_init(const esp_mqtt_client_config_t* c) {
  static const int initialized=mosquitto_lib_init();
  if(initialized!=MOSQ_ERR_SUCCESS) return nullptr;
  std::string uri=c->broker.address.uri;
  auto sep=uri.rfind(':');
  if(sep==std::string::npos || sep<=7) return nullptr;
  auto* h=new LinuxMqttClient;
  h->host=uri.substr(7,sep-7);
  h->port=std::atoi(uri.c_str()+sep+1);
  h->keepalive=c->session.keepalive;
  h->m=mosquitto_new(c->credentials.client_id,true,h);
  if(!h->m) { delete h; return nullptr; }
  auto& will=c->session.last_will;
  if((c->credentials.username && mosquitto_username_pw_set(h->m,c->credentials.username,c->credentials.authentication.password)) ||
     (will.topic && mosquitto_will_set(h->m,will.topic,strlen(will.msg),will.msg,will.qos,will.retain))) {
    esp_mqtt_client_destroy(h); return nullptr;
  }
  mosquitto_reconnect_delay_set(h->m,1,30,true);
  mosquitto_connect_callback_set(h->m,[](mosquitto*,void* p,int rc) {
    static_cast<LinuxMqttClient*>(p)->emit(rc==0?MQTT_EVENT_CONNECTED:MQTT_EVENT_DISCONNECTED);
  });
  mosquitto_disconnect_callback_set(h->m,[](mosquitto*,void* p,int) {
    static_cast<LinuxMqttClient*>(p)->emit(MQTT_EVENT_DISCONNECTED);
  });
  mosquitto_message_callback_set(h->m,[](mosquitto*,void* p,const mosquitto_message* m) {
    // Never replay retained light commands after reconnect.
    if(m->retain) return;
    static_cast<LinuxMqttClient*>(p)->emit(MQTT_EVENT_DATA,
       {m->topic,static_cast<int>(strlen(m->topic)),static_cast<const char*>(m->payload),
        m->payloadlen,m->payloadlen,0});
  });
  return h;
}
void esp_mqtt_client_register_event(esp_mqtt_client_handle_t h,int,LinuxMqttCallback cb,void* user) {
  h->callback=cb; h->user=user;
}
int esp_mqtt_client_start(esp_mqtt_client_handle_t h) {
  int rc=mosquitto_connect_async(h->m,h->host.c_str(),h->port,h->keepalive);
  if(!rc) rc=mosquitto_loop_start(h->m);
  h->started=rc==0;
  return rc;
}
void esp_mqtt_client_stop(esp_mqtt_client_handle_t h) {
  if(!h->started) return;
  mosquitto_disconnect(h->m);
  mosquitto_loop_stop(h->m,true);
  h->started=false;
}
void esp_mqtt_client_destroy(esp_mqtt_client_handle_t h) {
  if(h) { esp_mqtt_client_stop(h); mosquitto_destroy(h->m); delete h; }
}
int esp_mqtt_client_publish(esp_mqtt_client_handle_t h,const char* topic,const char* data,int length,int qos,int retain) {
  return mosquitto_publish(h->m,nullptr,topic,length,data,qos,retain);
}
int esp_mqtt_client_subscribe_single(esp_mqtt_client_handle_t h,const char* topic,int qos) {
  return mosquitto_subscribe(h->m,nullptr,topic,qos);
}
