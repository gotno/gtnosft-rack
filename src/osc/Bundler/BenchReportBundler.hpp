#pragma once

#include "../../bench/Bench.hpp"

#ifdef GTNOSFT_BENCH

#include "Bundler.hpp"
#include "../../bench/DetachedRenderCheck.hpp"

// replies to /bench/report with a snapshot of the benchmark stats
struct BenchReportBundler : Bundler {
  BenchReportBundler();
};

// replies to /bench/reset once stats have been cleared
struct BenchResetAckBundler : Bundler {
  BenchResetAckBundler(uint64_t generation);
};

// replies to a /bench toggle route (e.g. /bench/overlay_cache) on
// <address>/ack with the resulting state
struct BenchToggleAckBundler : Bundler {
  BenchToggleAckBundler(const std::string& address, bool enabled);
};

// marks the start or end of a /bench/detached_renders run
struct BenchDetachedRendersMarkBundler : Bundler {
  BenchDetachedRendersMarkBundler(const std::string& suffix, int32_t numModels);
};

// one model's result from a /bench/detached_renders run
struct BenchDetachedRendersModelBundler : Bundler {
  BenchDetachedRendersModelBundler(const bench::DetachedRenderCheck& check);
};

#endif
