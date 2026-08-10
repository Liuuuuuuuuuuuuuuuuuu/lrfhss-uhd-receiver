#include "lrfhss/burst_assembler.hpp"

#include <fftw3.h>

#include <algorithm>
#include <cmath>
#include <optional>
#include <stdexcept>

namespace lrfhss {
namespace {

constexpr double kPi = 3.141592653589793238462643383279502884;

float median(std::vector<float>& values) {
    if (values.empty()) return 0.0F;
    const auto middle = values.begin() + static_cast<std::ptrdiff_t>(values.size() / 2);
    std::nth_element(values.begin(), middle, values.end());
    return *middle;
}

std::uint64_t seconds_to_samples(double seconds, double rate) {
    return static_cast<std::uint64_t>(std::llround(seconds * rate));
}

} // namespace

class SpectralBurstAssembler::Impl {
 public:
    explicit Impl(const BurstAssemblerConfig& value) : config(value) {
        if (config.sample_rate <= 0 || config.detector_nfft < 16 ||
            config.detector_step == 0 || config.detector_step > config.detector_nfft) {
            throw std::runtime_error("invalid burst assembler FFT configuration");
        }
        input = fftwf_alloc_complex(config.detector_nfft);
        output = fftwf_alloc_complex(config.detector_nfft);
        if (!input || !output) {
            if (input) fftwf_free(input);
            if (output) fftwf_free(output);
            input = nullptr;
            output = nullptr;
            throw std::runtime_error("FFTW burst detector allocation failed");
        }
        power.resize(config.detector_nfft);
        window.resize(config.detector_nfft);
        for (std::size_t index = 0; index < window.size(); ++index) {
            window[index] = static_cast<float>(
                0.5 - 0.5 * std::cos(2.0 * kPi * index / (window.size() - 1)));
        }
        plan = fftwf_plan_dft_1d(static_cast<int>(config.detector_nfft),
                                 input, output, FFTW_FORWARD,
                                 FFTW_ESTIMATE);
        if (!plan) {
            fftwf_free(input);
            fftwf_free(output);
            input = nullptr;
            output = nullptr;
            throw std::runtime_error("FFTW burst detector plan creation failed");
        }
        pre_guard = seconds_to_samples(config.pre_guard_sec, config.sample_rate);
        post_guard = seconds_to_samples(config.post_guard_sec, config.sample_rate);
        end_silence = seconds_to_samples(config.end_silence_sec, config.sample_rate);
        minimum_burst = seconds_to_samples(config.minimum_burst_sec, config.sample_rate);
    }

    ~Impl() {
        if (plan) fftwf_destroy_plan(plan);
        if (input) fftwf_free(input);
        if (output) fftwf_free(output);
    }

    double score(std::uint64_t frame_start) {
        const auto offset = static_cast<std::size_t>(frame_start - buffer_start);
        double sample_power = 0.0;
        for (std::size_t index = 0; index < config.detector_nfft; ++index) {
            sample_power += std::norm(buffer[offset + index]);
            input[index][0] = buffer[offset + index].real() * window[index];
            input[index][1] = buffer[offset + index].imag() * window[index];
        }
        frame_rms = std::sqrt(sample_power / config.detector_nfft);
        fftwf_execute(plan);
        float maximum = 0.0F;
        for (std::size_t index = 0; index < config.detector_nfft; ++index) {
            power[index] = output[index][0] * output[index][0] +
                           output[index][1] * output[index][1];
            maximum = std::max(maximum, power[index]);
        }
        const float noise = median(power);
        return 10.0 * std::log10((maximum + 1e-30F) / (noise + 1e-30F));
    }

    std::optional<SampleBurst> finish(std::uint64_t requested_end) {
        const auto end = std::min(requested_end, total);
        if (end <= burst_start || end - burst_start < minimum_burst) return std::nullopt;
        if (burst_start < buffer_start || end > buffer_start + buffer.size()) {
            throw std::runtime_error("burst assembler ring invariant failed");
        }
        const auto first = static_cast<std::size_t>(burst_start - buffer_start);
        const auto last = static_cast<std::size_t>(end - buffer_start);
        SampleBurst result;
        result.start_sample = burst_start;
        result.peak_score_db = burst_peak_score;
        result.samples.assign(buffer.begin() + static_cast<std::ptrdiff_t>(first),
                              buffer.begin() + static_cast<std::ptrdiff_t>(last));
        return result;
    }

    void trim() {
        std::uint64_t keep_from = 0;
        if (in_burst) {
            keep_from = burst_start;
        } else {
            keep_from = next_frame > pre_guard ? next_frame - pre_guard : 0;
        }
        keep_from = std::min(keep_from, total);
        if (keep_from <= buffer_start) return;
        const auto erase_count = static_cast<std::size_t>(keep_from - buffer_start);
        buffer.erase(buffer.begin(), buffer.begin() + static_cast<std::ptrdiff_t>(erase_count));
        buffer_start = keep_from;
    }

    BurstAssemblerConfig config;
    std::vector<Sample> buffer;
    std::uint64_t buffer_start = 0;
    std::uint64_t total = 0;
    std::uint64_t next_frame = 0;
    bool in_burst = false;
    std::uint64_t burst_start = 0;
    std::uint64_t last_active_end = 0;
    double burst_peak_score = 0.0;
    double frame_rms = 0.0;
    std::uint64_t pre_guard = 0;
    std::uint64_t post_guard = 0;
    std::uint64_t end_silence = 0;
    std::uint64_t minimum_burst = 0;
    fftwf_complex* input = nullptr;
    fftwf_complex* output = nullptr;
    std::vector<float> power;
    std::vector<float> window;
    fftwf_plan plan = nullptr;
};

SpectralBurstAssembler::SpectralBurstAssembler(const BurstAssemblerConfig& config)
    : impl_(std::make_unique<Impl>(config)) {}

SpectralBurstAssembler::~SpectralBurstAssembler() = default;

std::vector<SampleBurst> SpectralBurstAssembler::push(std::span<const Sample> samples) {
    std::vector<SampleBurst> completed;
    impl_->buffer.insert(impl_->buffer.end(), samples.begin(), samples.end());
    impl_->total += samples.size();

    while (impl_->next_frame + impl_->config.detector_nfft <= impl_->total) {
        const auto frame_start = impl_->next_frame;
        const double frame_score = impl_->score(frame_start);
        const bool active = frame_score > impl_->config.detector_score_db &&
                            impl_->frame_rms >= impl_->config.detector_min_rms;
        if (active) {
            if (!impl_->in_burst) {
                impl_->in_burst = true;
                impl_->burst_start = frame_start > impl_->pre_guard
                                         ? frame_start - impl_->pre_guard
                                         : 0;
                impl_->burst_peak_score = frame_score;
            }
            impl_->last_active_end = frame_start + impl_->config.detector_nfft;
            impl_->burst_peak_score = std::max(impl_->burst_peak_score, frame_score);
        } else if (impl_->in_burst &&
                   frame_start >= impl_->last_active_end + impl_->end_silence) {
            if (auto burst = impl_->finish(impl_->last_active_end + impl_->post_guard)) {
                completed.push_back(std::move(*burst));
            }
            impl_->in_burst = false;
            impl_->burst_peak_score = 0.0;
        }
        impl_->next_frame += impl_->config.detector_step;
    }
    impl_->trim();
    return completed;
}

std::vector<SampleBurst> SpectralBurstAssembler::flush() {
    std::vector<SampleBurst> completed;
    if (impl_->in_burst) {
        if (auto burst = impl_->finish(impl_->last_active_end + impl_->post_guard)) {
            completed.push_back(std::move(*burst));
        }
        impl_->in_burst = false;
    }
    impl_->trim();
    return completed;
}

std::uint64_t SpectralBurstAssembler::total_samples() const { return impl_->total; }

} // namespace lrfhss
