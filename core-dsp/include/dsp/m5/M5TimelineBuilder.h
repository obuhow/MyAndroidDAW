#pragma once

#include "dsp/m5/M5TimelineStore.h"

#include <functional>
#include <string>

namespace dsp::m5 {

// Non-RT producer seam.  The analyzer owns its causal history and supplies one
// completed frame at a time; page boundaries therefore cannot reset analysis.
class M5TimelineBuilder {
  public:
    using ModulationProducer = std::function<bool(std::uint64_t, ModulationFrame &)>;
    using HarmonicProducer = std::function<bool(std::uint64_t, HarmonicContextFrame &)>;
    static bool buildModulation(M5TimelineStore &store, std::uint64_t count,
                                const ModulationProducer &producer, std::string *error = nullptr);
    static bool buildHarmonic(M5TimelineStore &store, std::uint64_t count,
                              const HarmonicProducer &producer, std::string *error = nullptr);
};

} // namespace dsp::m5
