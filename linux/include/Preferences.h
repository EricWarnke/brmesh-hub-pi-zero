#pragma once
#include <Arduino.h>
#include <map>
#include <string>
#include <vector>

namespace LinuxPrefs {
void setDirectory(std::string path);
}
class Preferences {
  using Bytes=std::vector<uint8_t>;
  std::map<std::string,Bytes> values_;
  std::string path_;
  bool readonly_=true, dirty_=false;
  size_t put(const char* k,const void* value,size_t size);
 public:
  bool begin(const char* ns,bool readonly);
  void end();
  String getString(const char* k,const char* fallback) const;
  uint8_t getUChar(const char* k,uint8_t fallback) const;
  uint16_t getUShort(const char* k,uint16_t fallback) const;
  bool getBool(const char* k,bool fallback) const;
  size_t getBytesLength(const char* k) const;
  size_t getBytes(const char* k,void* out,size_t cap) const;
  size_t putString(const char* k,const String& s) { return put(k,s.c_str(),s.length()); }
  size_t putUChar(const char* k,uint8_t s) { return put(k,&s,1); }
  size_t putUShort(const char* k,uint16_t s) {
    uint8_t b[]={static_cast<uint8_t>(s),static_cast<uint8_t>(s>>8)}; return put(k,b,2);
  }
  size_t putBool(const char* k,bool s) { return putUChar(k,s); }
  size_t putBytes(const char* k,const void* value,size_t size) { return put(k,value,size); }
  void remove(const char* k) { if(!readonly_ && values_.erase(k)) dirty_=true; }
};
