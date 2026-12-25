#pragma once

#include <csignal>

namespace tactix {

// Borrow the signals, never their values. A nested solve can run without
// a budget and must continue observing every caller until it returns.
class StopSignals {
  using Flag = const volatile sig_atomic_t *;
  Flag owner_, client_, local_;

public:
  constexpr StopSignals(Flag owner = nullptr, Flag client = nullptr, Flag local = nullptr)
      : owner_(owner), client_(client), local_(local == owner ? nullptr : local) {}

  bool requested() const {
    return (owner_ && *owner_) || (client_ && *client_) || (local_ && *local_);
  }
};

} // namespace tactix
