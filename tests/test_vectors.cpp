#include "lrfhss/decoder.hpp"
#include "lrfhss/autotx_payload.hpp"
#include "lrfhss/burst_assembler.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <utility>
#include <vector>

namespace {

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

void append(std::vector<int>& bits, unsigned value, int width) {
    for (int bit = width - 1; bit >= 0; --bit) bits.push_back((value >> bit) & 1U);
}

} // namespace

int main() {
    try {
        const std::vector<std::uint8_t> whitened = {
            0x84,0x60,0xCF,0x03,0x1F,0x3E,0xB9,0xD8,0x2C,0x43,0x1B,0x44,0xE8,0xCB,0xEF,0xCC,
            0x5D,0x68,0x63,0x2A,0x74,0xDF,0x13,0xEF,0x17,0x18,0x58,0x4D,0x47,0x32,0xC1,0xC1};
        const std::vector<std::uint8_t> decoded = {
            0xB7,0xF8,0x00,0xC8,0x01,0x02,0x59,0x08,0xC9,0x23,0x9E,0x1A,0x32,0xC4,0x0F,0x2F,
            0x13,0x0B,0x2C,0x96,0x2F,0x2D,0x91,0xBE,0xF1,0x80,0x87,0xD0,0x7C,0x32,0x3F,0x5B};
        require(lrfhss::crc16(whitened) == 0x5094, "CRC-16 vector failed");
        require(lrfhss::dewhiten(whitened) == decoded, "dewhitening vector failed");

        require(lrfhss::crc32c(std::span<const std::uint8_t>(
                    reinterpret_cast<const std::uint8_t*>("123456789"), 9)) == 0xE3069283U,
                "CRC32C check vector failed");
        const auto app = lrfhss::make_autotx_payload('B', 0x12345678U, 42U, 9876U);
        const auto parsed = lrfhss::parse_autotx_payload(app);
        require(parsed.valid, "autonomous payload round trip failed");
        require(parsed.device_id == 'B' && parsed.session_id == 0x12345678U &&
                    parsed.sequence == 42U && parsed.tx_tick_ms == 9876U,
                "autonomous payload fields failed");
        auto damaged = app;
        damaged[20] ^= 0x01U;
        require(!lrfhss::parse_autotx_payload(damaged).valid,
                "autonomous payload corruption was not detected");
        const auto app_v2 = lrfhss::make_autotx_payload_v2(
            'B', 0x12345678U, 43U, 12000U, 0x17AU, 731U);
        const auto parsed_v2 = lrfhss::parse_autotx_payload(app_v2);
        require(parsed_v2.valid && parsed_v2.version == 2 && parsed_v2.has_tx_profile,
                "autonomous payload v2 round trip failed");
        require(parsed_v2.hop_sequence == 0x17AU && parsed_v2.gap_after_ms == 731U,
                "autonomous payload v2 TX profile fields failed");
        auto damaged_v2 = app_v2;
        damaged_v2[18] ^= 0x01U;
        require(!lrfhss::parse_autotx_payload(damaged_v2).valid,
                "autonomous payload v2 metadata corruption was not detected");

        lrfhss::BurstAssemblerConfig burst_config;
        burst_config.sample_rate = 10'000;
        burst_config.detector_nfft = 256;
        burst_config.detector_step = 64;
        burst_config.detector_score_db = 20;
        burst_config.end_silence_sec = 0.10;
        burst_config.pre_guard_sec = 0.030;
        burst_config.post_guard_sec = 0.030;
        burst_config.minimum_burst_sec = 0.30;
        lrfhss::SpectralBurstAssembler assembler(burst_config);
        std::vector<lrfhss::Sample> synthetic(18'000);
        constexpr double pi = 3.14159265358979323846;
        for (const auto bounds : {std::pair{2'000, 7'000}, std::pair{10'000, 15'000}}) {
            for (int index = bounds.first; index < bounds.second; ++index) {
                const double phase = 2.0 * pi * 1'000.0 * index / burst_config.sample_rate;
                synthetic[static_cast<std::size_t>(index)] = {
                    static_cast<float>(std::cos(phase)), static_cast<float>(std::sin(phase))};
            }
        }
        std::vector<lrfhss::SampleBurst> bursts;
        for (std::size_t first = 0; first < synthetic.size(); first += 137) {
            const auto count = std::min<std::size_t>(137, synthetic.size() - first);
            auto ready = assembler.push(std::span<const lrfhss::Sample>(synthetic.data() + first, count));
            bursts.insert(bursts.end(), std::make_move_iterator(ready.begin()),
                          std::make_move_iterator(ready.end()));
        }
        auto flushed = assembler.flush();
        bursts.insert(bursts.end(), std::make_move_iterator(flushed.begin()),
                      std::make_move_iterator(flushed.end()));
        require(bursts.size() == 2, "spectral burst assembler did not emit two bursts");
        require(bursts[0].start_sample <= 2'000 &&
                    bursts[0].start_sample + bursts[0].samples.size() >= 7'000,
                "first spectral burst guard coverage failed");
        require(bursts[1].start_sample <= 10'000 &&
                    bursts[1].start_sample + bursts[1].samples.size() >= 15'000,
                "second spectral burst guard coverage failed");

        lrfhss::SpectralBurstAssembler continuous_assembler(burst_config);
        std::vector<lrfhss::Sample> continuous(18'000);
        for (int index = 2'000; index < 9'000; ++index) {
            const double phase = 2.0 * pi * 1'000.0 * index / burst_config.sample_rate;
            continuous[static_cast<std::size_t>(index)] += lrfhss::Sample{
                static_cast<float>(std::cos(phase)), static_cast<float>(std::sin(phase))};
        }
        for (int index = 6'000; index < 15'000; ++index) {
            const double phase = -2.0 * pi * 1'500.0 * index / burst_config.sample_rate;
            continuous[static_cast<std::size_t>(index)] += lrfhss::Sample{
                static_cast<float>(0.7 * std::cos(phase)), static_cast<float>(0.7 * std::sin(phase))};
        }
        auto continuous_bursts = continuous_assembler.push(continuous);
        auto continuous_flushed = continuous_assembler.flush();
        continuous_bursts.insert(
            continuous_bursts.end(), std::make_move_iterator(continuous_flushed.begin()),
            std::make_move_iterator(continuous_flushed.end()));
        require(continuous_bursts.size() == 1,
                "silence packetizer baseline must expose aggregate-activity merging");

        auto rms_config = burst_config;
        rms_config.detector_min_rms = 2.0;
        lrfhss::SpectralBurstAssembler rms_gated(rms_config);
        auto rms_bursts = rms_gated.push(synthetic);
        auto rms_flushed = rms_gated.flush();
        rms_bursts.insert(rms_bursts.end(),
                          std::make_move_iterator(rms_flushed.begin()),
                          std::make_move_iterator(rms_flushed.end()));
        require(rms_bursts.empty(), "minimum-RMS packetizer gate failed");

        lrfhss::Config candidate_config;
        candidate_config.sample_rate = 8192;
        candidate_config.detector_nfft = 1024;
        candidate_config.detector_step = 1024;
        candidate_config.detector_score_db = 12;
        std::vector<lrfhss::Sample> two_tone(2048);
        std::uint32_t noise_state = 1121;
        for (std::size_t index = 0; index < two_tone.size(); ++index) {
            const double strong_phase = 2.0 * pi * 800.0 * index / candidate_config.sample_rate;
            const double weak_phase = -2.0 * pi * 1200.0 * index / candidate_config.sample_rate;
            noise_state = noise_state * 1664525U + 1013904223U;
            const double noise_i = 0.02 * (static_cast<double>(noise_state >> 8U) / 16777216.0 - 0.5);
            noise_state = noise_state * 1664525U + 1013904223U;
            const double noise_q = 0.02 * (static_cast<double>(noise_state >> 8U) / 16777216.0 - 0.5);
            two_tone[index] = {
                static_cast<float>(std::cos(strong_phase) + 0.18 * std::cos(weak_phase) + noise_i),
                static_cast<float>(std::sin(strong_phase) + 0.18 * std::sin(weak_phase) + noise_q)};
        }
        const auto baseline_candidates = lrfhss::extract_spectral_candidates(
            two_tone, candidate_config, 1, 200.0);
        const auto shared_candidates = lrfhss::extract_spectral_candidates(
            two_tone, candidate_config, 4, 200.0);
        require(baseline_candidates.size() == 2,
                "single-maximum baseline did not retain one peak per frame");
        require(shared_candidates.size() == 4,
                "multi-peak extractor did not retain both simultaneous users");
        for (std::size_t frame = 0; frame < 2; ++frame) {
            const auto first = shared_candidates.begin() + static_cast<std::ptrdiff_t>(2 * frame);
            const auto last = first + 2;
            require(std::any_of(first, last, [](const lrfhss::SpectralCandidate& candidate) {
                        return std::abs(candidate.frequency_offset_hz - 800.0) < 10.0;
                    }),
                    "strong simultaneous user candidate is missing");
            require(std::any_of(first, last, [](const lrfhss::SpectralCandidate& candidate) {
                        return std::abs(candidate.frequency_offset_hz + 1200.0) < 10.0;
                    }),
                    "weak simultaneous user candidate was lost before association");
        }

        auto same_carrier = two_tone;
        for (std::size_t index = 0; index < same_carrier.size(); ++index) {
            const double weak_phase = -2.0 * pi * 1200.0 * index / candidate_config.sample_rate;
            same_carrier[index] -= lrfhss::Sample{
                static_cast<float>(0.18 * std::cos(weak_phase)),
                static_cast<float>(0.18 * std::sin(weak_phase))};
        }
        const auto unresolved_collision = lrfhss::extract_spectral_candidates(
            same_carrier, candidate_config, 4, 200.0);
        require(unresolved_collision.size() == 2,
                "same-carrier energy must not be fabricated into two user candidates");
        bool peak_limit_rejected = false;
        try {
            static_cast<void>(lrfhss::extract_spectral_candidates(
                same_carrier, candidate_config,
                lrfhss::kMaximumSpectralPeaksPerFrame + 1, 200.0));
        } catch (const std::runtime_error&) {
            peak_limit_rejected = true;
        }
        require(peak_limit_rejected, "unbounded spectral peak request was accepted");
        bool nonfinite_limit_rejected = false;
        try {
            static_cast<void>(lrfhss::extract_spectral_candidates(
                same_carrier, candidate_config, 4,
                std::numeric_limits<double>::quiet_NaN()));
        } catch (const std::runtime_error&) {
            nonfinite_limit_rejected = true;
        }
        require(nonfinite_limit_rejected, "non-finite spectral limit was accepted");
        auto nonfinite_iq = same_carrier;
        nonfinite_iq[0] = {std::numeric_limits<float>::quiet_NaN(), 0};
        bool nonfinite_iq_rejected = false;
        try {
            static_cast<void>(lrfhss::extract_spectral_candidates(
                nonfinite_iq, candidate_config, 4, 200.0));
        } catch (const std::runtime_error&) {
            nonfinite_iq_rejected = true;
        }
        require(nonfinite_iq_rejected, "non-finite IQ was accepted");

        lrfhss::Config frame_limit_config;
        frame_limit_config.sample_rate = 8192;
        frame_limit_config.detector_nfft = 2;
        frame_limit_config.detector_step = 1;
        std::vector<lrfhss::Sample> too_many_frames(
            lrfhss::kMaximumSpectralCandidateFrames + 2);
        bool frame_limit_rejected = false;
        try {
            static_cast<void>(lrfhss::extract_spectral_candidates(
                too_many_frames, frame_limit_config, 1, 200.0));
        } catch (const std::runtime_error&) {
            frame_limit_rejected = true;
        }
        require(frame_limit_rejected, "unbounded spectral frame request was accepted");

        const auto bounded_iq_path = std::filesystem::temp_directory_path() /
            ("lrfhss-bounded-read-" + std::to_string(
                reinterpret_cast<std::uintptr_t>(&too_many_frames)) + ".cf32");
        lrfhss::write_cf32_le(bounded_iq_path.string(), std::vector<lrfhss::Sample>(3));
        bool bounded_read_rejected = false;
        try {
            static_cast<void>(lrfhss::read_cf32_le(bounded_iq_path.string(), 2));
        } catch (const std::runtime_error&) {
            bounded_read_rejected = true;
        }
        std::filesystem::remove(bounded_iq_path);
        require(bounded_read_rejected, "opened IQ stream ignored the sample limit");

        std::vector<int> header_data;
        append(header_data, 32, 8);  // payload length
        append(header_data, 0, 3);   // GMSK
        append(header_data, 0, 2);   // CR 5/6
        append(header_data, 0, 1);   // FCC grid
        append(header_data, 1, 1);   // hopping enabled
        append(header_data, 9, 4);   // BW 1574.2 kHz
        append(header_data, 314, 9); // hop sequence 0x13A
        append(header_data, 2, 2);   // three Header replicas
        append(header_data, 0, 2);   // future use
        require(header_data.size() == 32, "Header test vector sizing failed");
        require(lrfhss::crc8(header_data) == 0xAF, "CRC-8 vector failed");

        const auto mask = lrfhss::payload_puncture_mask(834, 0);
        require(std::count(mask.begin(), mask.end(), true) == 334, "puncture sizing failed");
        const auto mask_cr23 = lrfhss::payload_puncture_mask(834, 1);
        require(std::count(mask_cr23.begin(), mask_cr23.end(), true) == 417,
                "CR 2/3 puncture sizing failed");
        const auto mask_cr13 = lrfhss::payload_puncture_mask(834, 3);
        require(std::count(mask_cr13.begin(), mask_cr13.end(), true) == 834,
                "CR 1/3 puncture sizing failed");
        const auto positions = lrfhss::payload_interleaver_positions(334);
        auto sorted = positions;
        std::sort(sorted.begin(), sorted.end());
        for (std::size_t k = 0; k < sorted.size(); ++k) require(sorted[k] == k, "interleaver permutation failed");

        std::cout << "all LR-FHSS unit vectors passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
