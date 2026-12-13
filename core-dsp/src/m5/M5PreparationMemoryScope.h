#pragma once

// The host witness compiles the annotated translation units with allocation
// scopes enabled. The normal library, including Android, has no tracking code.
#ifdef M5_PREPARATION_MEMORY_WITNESS
namespace dsp::m5::preparation_memory {
enum class Category {
    Untracked,
    SourcePcm,
    Analysis,
    MicroTuner,
    KeysTail,
    SpectralScratch,
    PcmPool,
    TimelinePool,
    Prefetch,
    Metadata,
    DspPdc,
    Count
};

extern thread_local Category category;

class Scope {
  public:
    explicit Scope(Category next) noexcept : previous_(category) { category = next; }
    ~Scope() { category = previous_; }
    Scope(const Scope &) = delete;
    Scope &operator=(const Scope &) = delete;

  private:
    Category previous_;
};
} // namespace dsp::m5::preparation_memory

#define M5_PREPARATION_MEMORY(name)                                                                \
    const ::dsp::m5::preparation_memory::Scope memoryScope(                                        \
        ::dsp::m5::preparation_memory::Category::name)
#else
#define M5_PREPARATION_MEMORY(name) static_cast<void>(0)
#endif
