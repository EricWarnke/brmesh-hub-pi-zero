#include <BaseCore.h>
#include <BasePage.h>
#include <Preferences.h>
#include <esp_random.h>
#include <csignal>
#include <atomic>
#include <stdexcept>
#include <thread>
#include <poll.h>
#include <sys/stat.h>

#include "MeshApi.h"
#include "MeshHub.h"
#include "MeshMqtt.h"
#include "MeshPage.h"
#include "MeshWeb.h"
#include "RadioLinux.h"
#include "LinuxWake.h"

namespace {
constexpr char VERSION[]="1.2.0-linux-dev";
// Longest the loop sleeps with nothing to do. Radio frames, HTTP requests
// and MQTT messages wake it at once; this only paces housekeeping (settings
// save debounce, MQTT and Bluetooth retries), which works in seconds.
constexpr int IDLE_WAIT_MS=250;
volatile std::sig_atomic_t stopRequested=0;
void stop(int) { stopRequested=1; }
void substitute(std::string& s,const std::string& key,const std::string& value) {
  const auto i=s.find(key); if(i!=std::string::npos) s.replace(i,key.size(),value);
}
std::string makePage() {
  // Keep the upstream theme, tabs, light cards and their JavaScript.
  // The removed base sections manage only ESP WiFi, flash and hardware.
  std::string page=BASE_PAGE_HTML;
  const auto end=page.find("<section class=\"card\" data-page=\"settings\">");
  if(end==std::string::npos) throw std::runtime_error("Upstream base page layout changed");
  page.resize(end);
  page+=R"HTML(
<section class="card" data-page="settings">
  <h2>Linux host</h2><p>This hub is served through an SSH tunnel.
  Network setup, software updates and service startup are managed by Linux.</p>
</section>
</main>
<script>
const $ = id => document.getElementById(id);
const esc = s => String(s).replace(/[&<>"']/g, c => ({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[c]));
function showPage() {
  const wanted = location.hash.slice(1);
  const links = [...document.querySelectorAll('#tabs a')];
  const page = links.some(a => a.dataset.tab === wanted) ? wanted : 'main';
  $('tabs').hidden = false;
  document.querySelectorAll('main > section.card').forEach(c => {
    c.hidden = (c.dataset.page || 'main') !== page;
  });
  document.querySelectorAll('#tabs a').forEach(a => a.classList.toggle('on', a.dataset.tab === page));
}
window.addEventListener('hashchange', showPage);
function setMsg(el, text, ok) { el.textContent = text; el.className = 'msg' + (ok === undefined ? '' : ok ? ' ok' : ' bad'); }
async function post(url, data) {
  const r = await fetch(url, {method: 'POST', body: new URLSearchParams(data)});
  try { return await r.json(); } catch (e) { return {ok: false, message: 'HTTP ' + r.status}; }
}
$('ver').textContent = 'v%VERSION%';
$('mode').textContent = 'Linux';
showPage();
</script>
<script>%APP_JS%</script>
</body></html>)HTML";
  substitute(page,"%TITLE%","BRMesh Hub");
  substitute(page,"%TITLE%","BRMesh Hub");
  substitute(page,"%VERSION%",VERSION);
  substitute(page,"%APP_HTML%",MESH_HTML);
  substitute(page,"%APP_JS%",MESH_JS);
  return page;
}
int number(const char* s,int low,int high) {
  size_t end;
  const int n=std::stoi(s,&end);
  if(s[end] || n<low || n>high) throw std::runtime_error("Argument out of range");
  return n;
}
}

int main(int argc,char** argv) {
  try {
    int port=8765, hci=0, idleWait=IDLE_WAIT_MS;
    std::string state="/var/lib/brmesh-hub";
    bool test=false;
    for(int i=1;i<argc;i++) {
      std::string option=argv[i];
      if(option=="--help") {
        std::puts("brmesh-hub-linux [--port 8765] [--hci 0] [--state-dir /var/lib/brmesh-hub] [--hci-filter]");
        return 0;
      }
#ifdef BRMESH_ENABLE_TEST_RADIO
      if(option=="--test-radio") { test=true; continue; }
#endif
      // Experimental: drop non-BRMesh adverts in the kernel (HciFilter.h).
      if(option=="--hci-filter") { MeshRadio::setLinuxKernelFilter(true); continue; }
      if(++i>=argc) throw std::runtime_error("Missing argument for "+option);
#ifdef BRMESH_ENABLE_TEST_RADIO
      // Lets tests stretch the housekeeping interval so a missed wake-up
      // shows as a long stall instead of a random delay of up to 250 ms.
      if(option=="--idle-wait-ms") { idleWait=number(argv[i],10,60000); continue; }
#endif
      if(option=="--port") port=number(argv[i],1024,65535);
      else if(option=="--hci") hci=number(argv[i],0,65535);
      else if(option=="--state-dir") state=argv[i];
      else throw std::runtime_error("Unknown option: "+option);
    }
    if(test && state=="/var/lib/brmesh-hub") throw std::runtime_error("Use a separate test state directory");
    umask(0077);
    if(LinuxWake::fd()<0) throw std::runtime_error("Cannot create the main loop wake event");
    LinuxPrefs::setDirectory(state);
    std::signal(SIGINT,stop); std::signal(SIGTERM,stop);
    std::recursive_mutex lock;
    auto& web=BaseCore::server();
    web.configure(lock,port);
    const std::string page=makePage();
    web.on("/",HTTP_GET,[&] { web.send(200,"text/html; charset=utf-8",page); });
    if(web.bindPort(port)<0) throw std::runtime_error("Cannot bind loopback HTTP; is the old controller still running?");
    char key[9];
    std::snprintf(key,sizeof(key),"%08X",esp_random());
    MeshHub::Config cfg;
    cfg.defaultMeshKey=key;
    // Persist the initial key before the first bind, not only in RAM.
    Preferences p;
    p.begin("brmesh",false);
    if(p.getString("key","").isEmpty()) p.putString("key",key);
    p.end();
    MeshRadio::selectLinuxAdapter(hci,test);
    MeshHub::begin(cfg);
    MeshMqtt::begin(VERSION);
    MeshWeb::begin();
    MeshApi::begin(VERSION);
    if(!MeshRadio::begin()) MeshHub::log("Bluetooth is not ready; check hci index, power and permissions");
    std::atomic_bool httpFailed=false;
    std::thread http([&] { if(!web.listenBound()) httpFailed=true; });
    std::fprintf(stderr,"BRMesh Hub %s on http://127.0.0.1:%d\n",VERSION,port);
    try {
      while(!stopRequested && !httpFailed) {
        int wait=idleWait, radio=-1;
        {
          std::lock_guard guard(lock);
          MeshRadio::loop();
          MeshHub::loop();
          MeshMqtt::loop();
#ifdef BRMESH_ENABLE_TEST_RADIO
          if(test && MeshHub::scanning() && MeshHub::lights().empty() && MeshHub::discovered().empty()) {
            MeshRadio::RxPacket p{};
            const uint8_t payload[]={0x4e,0xb1,0x7a,0x50,0xec,0x0b,0xf1,0x0f,0x00,0xe9,0xa1,0xa8,0x5e,0x36,0x7b,0xc4};
            p.len=sizeof(payload); p.rssi=-55; std::memcpy(p.data,payload,p.len);
            MeshRadio::injectLinuxTestFrame(p);
          }
          // The simulated radio injects scan replies from this loop.
          if(test && MeshHub::scanning() && MeshHub::lights().empty() && MeshHub::discovered().empty())
            wait=std::min(wait,10);
#endif
          const int due=MeshRadio::linuxTimeoutMs();
          if(due>=0) wait=std::min(wait,due);
          // MeshMqtt::loop() can queue a job after MeshHub::loop() has run
          // the TX scheduler, and its wake-up is drained below. Go round
          // again at once if a queued job could be sent now.
          if(MeshHub::queueLength()>0 && MeshRadio::ready() && !MeshRadio::busy()) wait=0;
          radio=MeshRadio::linuxFd();
        }
        // Sleep until a radio frame, a request from another thread, the
        // end of the current broadcast, or the housekeeping interval.
        // Signals interrupt poll(), so stop requests are seen at once.
        pollfd fds[2]={{LinuxWake::fd(),POLLIN,0},{radio,POLLIN,0}};
        poll(fds,2,wait);
        LinuxWake::drain();
      }
    } catch(const std::exception& ex) {
      std::fprintf(stderr,"Hub loop failed: %s\n",ex.what());
      web.stop(); http.join(); MeshRadio::stopLinuxRadio(); return 1;
    }
    web.stop();
    http.join();
    MeshRadio::stopLinuxRadio();
    return 0;
  } catch(const std::exception& ex) {
    std::fprintf(stderr,"BRMesh Hub: %s\n",ex.what());
    return 1;
  }
}
