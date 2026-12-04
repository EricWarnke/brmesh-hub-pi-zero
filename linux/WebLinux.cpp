#include <BaseCore.h>
#include <LinuxWake.h>
#include <Preferences.h>
#include <unistd.h>
#include <random>

namespace {
WebServer web;
int localPort=8765;
}
WebServer& BaseCore::server() { return web; }
bool BaseCore::authorize() { return true; } // All routes pass loopback Host/Origin gate first.
String BaseCore::hostname() {
  char name[128]{};
  return gethostname(name,sizeof(name)-1)==0 ? name : "brmesh-hub";
}
String BaseCore::configurationUrl() { return "http://127.0.0.1:"+String(localPort)+"/"; }
String BaseCore::nodeSuffix() {
  Preferences p;
  p.begin("linux",false);
  auto value=p.getString("mqtt_node","");
  if(value.isEmpty()) {
    std::random_device random;
    char id[13];
    snprintf(id,sizeof(id),"%06x%06x",unsigned(random()&0xffffffu),unsigned(random()&0xffffffu));
    value=id;
    p.putString("mqtt_node",value);
  }
  p.end();
  return value;
}

void WebServer::configure(std::recursive_mutex& lock,int port) {
  lock_=&lock;
  localPort=port;
  server_.new_task_queue=[] { return new httplib::ThreadPool(2,2,16); };
  server_.set_read_timeout(4,0);
  server_.set_write_timeout(4,0);
  server_.set_keep_alive_max_count(4);
  server_.set_payload_max_length(8192);
  server_.set_pre_routing_handler([port](const httplib::Request& req,httplib::Response& res) {
    const auto host=req.get_header_value("Host");
    const auto origin=req.get_header_value("Origin");
    const auto site=req.get_header_value("Sec-Fetch-Site");
    res.set_header("Cache-Control","no-store");
    res.set_header("X-Content-Type-Options","nosniff");
    res.set_header("X-Frame-Options","DENY");
    res.set_header("Content-Security-Policy","default-src 'self'; script-src 'self' 'unsafe-inline'; style-src 'self' 'unsafe-inline'; frame-ancestors 'none'; form-action 'self'");
    if((host!="127.0.0.1:"+std::to_string(port) && host!="localhost:"+std::to_string(port)) ||
       (!origin.empty() && origin!="http://"+host) ||
       (!site.empty() && site!="same-origin" && site!="none")) {
      res.status=403;
      res.set_content("Use the local SSH tunnel to reach the hub.","text/plain");
      return httplib::Server::HandlerResponse::Handled;
    }
    return httplib::Server::HandlerResponse::Unhandled;
  });
}
void WebServer::route(std::string path,HttpMethod method,std::function<void()> fn) {
  auto handler=[this,fn=std::move(fn)](const httplib::Request& req,httplib::Response& resp) {
    std::lock_guard lock(*lock_);
    req_=&req; resp_=&resp;
    try { fn(); }
    catch(const std::exception& ex) {
      std::fprintf(stderr,"Hub handler: %s\n",ex.what());
      resp.status=500; resp.set_content("Hub operation failed.","text/plain");
    }
    req_=nullptr; resp_=nullptr;
    LinuxWake::notify();  // let the main loop act on queued commands now
  };
  switch(method) {
    case HTTP_GET: server_.Get(path,handler); break;
    case HTTP_POST: server_.Post(path,handler); break;
    case HTTP_PUT: server_.Put(path,handler); break;
    case HTTP_PATCH: server_.Patch(path,handler); break;
    case HTTP_DELETE: server_.Delete(path,handler); break;
  }
}
void WebServer::on(UriBraces path,HttpMethod m,std::function<void()> fn) {
  std::string rx=path.pattern;
  for(size_t n=0;(n=rx.find("{}",n))!=std::string::npos;) rx.replace(n,2,"([^/]+)");
  route(rx,m,std::move(fn));
}
