#pragma once

#include "kernel/types.hpp"

#include <cstdint>

namespace tactix {

struct Kernel;
struct FactorContinuation;
struct FxPlan;

// Grid selection and initial extension effort shared by native and public doses.
struct FactorSelection {
  // Reserve equal shares of the initial grant for index construction and
  // for finding and publishing a gate. Neither stage owns the whole grant.
  static constexpr unsigned first_fx_stages = 2;

  bool fx_allowed = true;
  bool seek_first_fx = false;
  uint64_t fx_discovery_ticks = 0;
  // The last growth step abandoned before candidate selection, and the
  // effort the strategy reserves to price the next such step.
  uint64_t discarded_ticks = 0, discarded_columns = 0;
  uint64_t preview_grant = 0, preview_price = 0;
  FactorContinuation *continuation = nullptr;
  virtual ~FactorSelection() = default;
  virtual void set_bound(uint32_t) {}
  virtual uint32_t extension_growth_bound() const { return 0; }
  virtual bool accept_first_fx(const Kernel &, const FxPlan &, uint64_t) const { return true; }
  virtual void begin_sweep(const Kernel &) {}
  virtual void end_sweep() {}
  virtual double seed_score(const Kernel &, Lit seed,
                            double reference_score) = 0;
  virtual double next_factor_score(const Kernel &, Lit candidate,
                                   uint32_t cofactor, Lit seed,
                                   double reference_score) = 0;
  virtual bool accept(uint32_t rows, uint32_t columns, int delta) = 0;
};

} // namespace tactix
