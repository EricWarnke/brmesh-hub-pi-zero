#include <Preferences.h>
#include <ArduinoJson.h>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <sys/stat.h>
#include <unistd.h>

namespace {
std::string directory;
constexpr size_t MAX_FILE=65536;
int nibble(char c) {
  return c>='0'&&c<='9' ? c-'0' : c>='a'&&c<='f' ? c-'a'+10 : -1;
}
}
void LinuxPrefs::setDirectory(std::string path) {
  if(!std::filesystem::exists(path)) {
    if(!std::filesystem::create_directory(path) || chmod(path.c_str(),0700))
      throw std::runtime_error("Cannot create private settings directory");
  }
  struct stat s{};
  if(lstat(path.c_str(),&s) || !S_ISDIR(s.st_mode) || s.st_uid!=geteuid() || (s.st_mode&0077))
    throw std::runtime_error("Settings directory must be owned by this user and mode 0700");
  directory=std::move(path);
}
bool Preferences::begin(const char* ns,bool readonly) {
  readonly_=readonly; dirty_=false; values_.clear();
  path_=directory+"/"+ns+".json";
  if(!std::filesystem::exists(path_)) return true;
  if(std::filesystem::file_size(path_)>MAX_FILE) throw std::runtime_error("Settings are too large");
  std::ifstream stream(path_);
  JsonDocument doc;
  if(deserializeJson(doc,stream) || !doc.is<JsonObject>())
    throw std::runtime_error("Cannot read settings: "+path_);
  for(JsonPairConst kv:doc.as<JsonObjectConst>()) {
    const char* hex=kv.value().as<const char*>();
    if(!hex || strlen(hex)%2) throw std::runtime_error("Invalid settings encoding");
    Bytes b;
    for(size_t i=0,n=strlen(hex);i<n;i+=2) {
      const int a=nibble(hex[i]), c=nibble(hex[i+1]);
      if(a<0 || c<0) throw std::runtime_error("Invalid settings data");
      b.push_back(static_cast<uint8_t>((a<<4)|c));
    }
    values_[kv.key().c_str()]=std::move(b);
  }
  return true;
}
void Preferences::end() {
  if(readonly_ || !dirty_) return;
  JsonDocument doc;
  for(const auto& [k,v]:values_) {
    static const char alphabet[]="0123456789abcdef";
    std::string hex;
    for(auto b:v) { hex+=alphabet[b>>4]; hex+=alphabet[b&15]; }
    doc[k]=hex;
  }
  std::string text;
  serializeJson(doc,text);
  if(text.size()>MAX_FILE) throw std::runtime_error("Settings exceed storage limit");
  std::string tmp=path_+".tmp.XXXXXX";
  int fd=mkstemp(tmp.data());
  if(fd<0) throw std::runtime_error("Cannot create settings file");
  const bool written=write(fd,text.data(),text.size())==static_cast<ssize_t>(text.size()) && fsync(fd)==0;
  const int closed=close(fd);
  if(!written || closed || rename(tmp.c_str(),path_.c_str())) {
    unlink(tmp.c_str()); throw std::runtime_error("Cannot save settings");
  }
  dirty_=false;
}
size_t Preferences::put(const char* k,const void* data,size_t size) {
  if(readonly_) return 0;
  const auto* p=static_cast<const uint8_t*>(data);
  values_[k]=Bytes(p,p+size); dirty_=true;
  return size;
}
String Preferences::getString(const char* k,const char* d) const {
  auto i=values_.find(k);
  return i==values_.end() ? String(d) : String(std::string(i->second.begin(),i->second.end()));
}
uint8_t Preferences::getUChar(const char* k,uint8_t d) const {
  uint8_t value; return getBytes(k,&value,1)==1 ? value : d;
}
uint16_t Preferences::getUShort(const char* k,uint16_t d) const {
  uint8_t b[2]; return getBytes(k,b,2)==2 ? b[0]|(b[1]<<8) : d;
}
bool Preferences::getBool(const char* k,bool d) const { return getUChar(k,d)!=0; }
size_t Preferences::getBytesLength(const char* k) const {
  auto i=values_.find(k); return i==values_.end() ? 0 : i->second.size();
}
size_t Preferences::getBytes(const char* k,void* out,size_t cap) const {
  auto i=values_.find(k);
  if(i==values_.end() || i->second.size()>cap) return 0;
  memcpy(out,i->second.data(),i->second.size()); return i->second.size();
}
