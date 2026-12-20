// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <cstdint>
#include <optional>

namespace blackfin::bench {

struct Counts {
  double instructions;
  double cycles;
};

class Counters {
public:
  Counters();
  ~Counters();
  Counters(const Counters &) = delete;
  Counters &operator=(const Counters &) = delete;

  void start();
  [[nodiscard]] std::optional<Counts> stop() const;

  [[nodiscard]] bool available() const noexcept { return instructions_ >= 0 && cycles_ >= 0; }

private:
  int instructions_{-1};
  int cycles_{-1};
#if defined(__linux__)
  std::uint64_t enabled_before_{};
  std::uint64_t running_before_{};
#endif
};

}
