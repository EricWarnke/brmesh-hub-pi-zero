// Test only: reproduce an unavailable resolver on the first MQTT attempt.
#include <atomic>
#include <cstring>
#include <dlfcn.h>
#include <netdb.h>

extern "C" int getaddrinfo(const char* host, const char* service,
                           const addrinfo* hints, addrinfo** result) {
  using RealResolver = decltype(&getaddrinfo);
  static const auto resolve = reinterpret_cast<RealResolver>(dlsym(RTLD_NEXT, "getaddrinfo"));
  static std::atomic_bool failed{false};
  if (host && std::strcmp(host, "late-broker.test") == 0) {
    if (!failed.exchange(true)) return EAI_AGAIN;
    host = "127.0.0.1";
  }
  return resolve(host, service, hints, result);
}
