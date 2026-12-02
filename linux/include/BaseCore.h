#pragma once
#include <Arduino.h>
#include <functional>
#include <mutex>
#include <httplib.h>
#include <uri/UriBraces.h>
enum HttpMethod { HTTP_GET, HTTP_POST, HTTP_PUT, HTTP_PATCH, HTTP_DELETE };
class WebServer {
  httplib::Server server_;
  const httplib::Request* req_=nullptr;
  httplib::Response* resp_=nullptr;
  std::recursive_mutex* lock_=nullptr;
  void route(std::string path,HttpMethod method,std::function<void()> fn);
 public:
  void configure(std::recursive_mutex& lock,int port);
  bool listen(int port) { return server_.listen("127.0.0.1",port); }
  int bindPort(int port) { return server_.bind_to_port("127.0.0.1",port)?port:-1; }
  bool listenBound() { return server_.listen_after_bind(); }
  void stop() { server_.stop(); }
  void on(const char* path,HttpMethod m,std::function<void()> fn) { route(path,m,std::move(fn)); }
  void on(UriBraces path,HttpMethod m,std::function<void()> fn);
  bool hasArg(const char* name) const { return req_->has_param(name); }
  String arg(const char* name) const {
    return !strcmp(name,"plain") ? req_->body : req_->get_param_value(name);
  }
  String pathArg(size_t n) const { return n+1<req_->matches.size()?req_->matches[n+1].str():""; }
  // cpp-httplib decodes request paths before regex matching.
  static String urlDecode(const String& alreadyDecoded) { return alreadyDecoded; }
  void sendHeader(const char* name,const char* value) { resp_->set_header(name,value); }
  void send(int status,const char* kind,const String& body) {
    resp_->status=status; resp_->set_content(body.c_str(),body.length(),kind);
  }
};
namespace BaseCore {
WebServer& server();
bool authorize();
inline bool isConnected() { return true; }
inline bool isPortalMode() { return false; }
String hostname();
String configurationUrl();
String nodeSuffix();
}
