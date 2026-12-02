#pragma once
// The small Arduino surface used by the shared BRMesh Hub sources.
#include <algorithm>
#include <chrono>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <type_traits>
#define PROGMEM
class String {
  std::string s_;
 public:
  String() = default;
  String(const char* s) : s_(s ? s : "") {}
  String(const char* s, size_t n) : s_(s ? std::string(s,n) : "") {}
  String(std::string s) : s_(std::move(s)) {}
  String(char c) : s_(1,c) {}
  template<class T, std::enable_if_t<std::is_integral_v<T>, int> = 0>
  String(T n) : s_(std::to_string(n)) {}
  const char* c_str() const { return s_.c_str(); }
  size_t length() const { return s_.size(); }
  size_t size() const { return s_.size(); }
  auto begin() const { return s_.begin(); }
  auto end() const { return s_.end(); }
  void remove(size_t at) { if(at<length()) s_.erase(at); }
  bool isEmpty() const { return s_.empty(); }
  char operator[](size_t i) const { return i<s_.size() ? s_[i] : 0; }
  char charAt(size_t i) const { return (*this)[i]; }
  void reserve(size_t n) { s_.reserve(n); }
  bool concat(const char* s) { if(s) s_+=s; return true; }
  String& operator+=(const String& x) { s_+=x.s_; return *this; }
  friend String operator+(String a, const String& b) { return a+=b; }
  friend bool operator==(const String& a,const String& b) { return a.s_==b.s_; }
  friend bool operator!=(const String& a,const String& b) { return !(a==b); }
  friend bool operator<(const String& a,const String& b) { return a.s_<b.s_; }
  void trim() {
    const auto f=s_.find_first_not_of(" \t\r\n\f\v");
    if(f==std::string::npos) { s_.clear(); return; }
    s_=s_.substr(f,s_.find_last_not_of(" \t\r\n\f\v")-f+1);
  }
  bool startsWith(const String& s) const { return s_.compare(0,s.length(),s.s_)==0; }
  bool endsWith(const String& s) const {
    return length()>=s.length() && s_.compare(length()-s.length(),s.length(),s.s_)==0;
  }
  String substring(size_t from,size_t until=std::string::npos) const {
    return from<=length() && until>=from ? s_.substr(from,until-from) : "";
  }
  int indexOf(const char* s) const { auto n=s_.find(s); return n==std::string::npos ? -1 : static_cast<int>(n); }
  int indexOf(char c) const {
    auto n=s_.find(c); return n==std::string::npos ? -1 : static_cast<int>(n);
  }
  long toInt() const { return std::strtol(c_str(),nullptr,10); }
  void toUpperCase() { for(auto& c:s_) c=static_cast<char>(std::toupper(static_cast<unsigned char>(c))); }
  void toLowerCase() { for(auto& c:s_) c=static_cast<char>(std::tolower(static_cast<unsigned char>(c))); }
  bool equalsIgnoreCase(String b) const { auto a=*this; a.toLowerCase(); b.toLowerCase(); return a==b; }
};
using std::min;
using std::max;
template<class T,class L,class U> T constrain(T x,L lo,U hi) {
  return std::clamp(x,static_cast<T>(lo),static_cast<T>(hi));
}
inline uint32_t millis() {
  static const auto start=std::chrono::steady_clock::now()-std::chrono::milliseconds(1);
  return std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::steady_clock::now()-start).count();
}
struct LinuxSerial {
  template<class... Arg> void printf(const char* format, Arg... arg) { std::fprintf(stderr,format,arg...); }
};
inline LinuxSerial Serial;
