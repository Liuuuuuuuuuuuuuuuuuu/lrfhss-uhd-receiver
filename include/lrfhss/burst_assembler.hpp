#pragma once

#include "lrfhss/decoder.hpp"

#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace lrfhss {

struct BurstAssemblerConfig {
    double sample_rate = 2.5e6;
    std::size_t detector_nfft = 32768;
    std::size_t detector_step = 8192;
    double detector_score_db = 35.0;
    double detector_min_rms = 0.0;
    double end_silence_sec = 0.20;
    double pre_guard_sec = 0.060;
    double post_guard_sec = 0.060;
    double minimum_burst_sec = 0.50;
};

struct SampleBurst {
    std::uint64_t start_sample = 0;
    std::vector<Sample> samples;
    double peak_score_db = 0.0;
};

class SpectralBurstAssembler {
 public:
    explicit SpectralBurstAssembler(const BurstAssemblerConfig& config = {});
    ~SpectralBurstAssembler();
    SpectralBurstAssembler(const SpectralBurstAssembler&) = delete;
    SpectralBurstAssembler& operator=(const SpectralBurstAssembler&) = delete;

    std::vector<SampleBurst> push(std::span<const Sample> samples);
    std::vector<SampleBurst> flush();
    std::uint64_t total_samples() const;

 private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace lrfhss
