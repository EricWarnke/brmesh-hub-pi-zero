#pragma once
#include <cstdint>

namespace LinuxHci {
constexpr int remainingMs(std::uint32_t start, std::uint32_t now) {
  constexpr std::uint32_t timeoutMs=400;
  const std::uint32_t elapsed=now-start;
  return elapsed>=timeoutMs ? 0 : static_cast<int>(timeoutMs-elapsed);
}
}
