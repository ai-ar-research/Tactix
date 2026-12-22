// Private ConflictAnalysis helper, shared with its fixed ordering fixture.
#pragma once

#include "kernel/kernel.hpp"
#include <algorithm>
#include <span>

namespace tactix {

// Both learned literals and queue bumps need a stable order by a 32-bit key.
template <class Key>
static void stable_rank_sort(std::span<uint32_t> items,
                             std::vector<uint32_t> &scratch, Key key) {
  const size_t n = items.size();
  if (n < 32) { // Small sets cost less to insert than to histogram.
    for (size_t i = 1; i < n; ++i) {
      const uint32_t item = items[i], rank = key(item);
      size_t j = i;
      while (j && key(items[j - 1]) > rank) {
        items[j] = items[j - 1];
        --j;
      }
      items[j] = item;
    }
    return;
  }

  scratch.resize(n);
  auto *src = items.data(), *dst = scratch.data();
  // On the first pass collect every bit that varies. A constant byte
  // preserves the current order and needs no later pass.
  const uint32_t first = key(src[0]);
  uint32_t varying = 0;
  for (unsigned shift = 0; shift < 32; shift += 8) {
    const uint32_t mask = 0xffu << shift;
    if (shift && !(varying & mask))
      continue;
    uint32_t count[257] = {};
    for (size_t i = 0; i < n; ++i) {
      const uint32_t rank = key(src[i]);
      if (!shift)
        varying |= rank ^ first;
      ++count[1 + ((rank >> shift) & 0xff)];
    }
    if (!(varying & mask))
      continue;
    for (unsigned i = 1; i <= 256; ++i)
      count[i] += count[i - 1];
    for (size_t i = 0; i < n; ++i)
      dst[count[(key(src[i]) >> shift) & 0xff]++] = src[i];
    std::swap(src, dst);
  }
  if (src != items.data())
    std::copy_n(src, n, items.data());
}

// Keep the UIP first. Group the tail by descending level in deduction order.
// OTFS scratch is dead here and its next consumer clears it before use.
static void radix_sort_learned_by_level(Kernel &k, std::vector<Lit> &learned) {
  assert(!learned.empty());
  stable_rank_sort(std::span(learned).subspan(1), k.otfs_scratch,
                   [&](Lit l) { return ~k.var_level(var_of(l)); });
}

} // namespace tactix
