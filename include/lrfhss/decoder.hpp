#pragma once

#include <complex>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

namespace lrfhss {

using Sample = std::complex<float>;

struct Config {
    double sample_rate = 2.5e6;
    double center_frequency = 923.2e6;
    double bit_rate = 488.28125;
    int header_bits = 114;
    int payload_fragment_bits = 50;
    std::uint32_t sync_word = 0x12AD101B;

    std::size_t detector_nfft = 32768;
    std::size_t detector_step = 8192;
    double detector_score_db = 35.0;
    double hop_change_hz = 10e3;
    double header_classify_sec = 0.16;
    double packet_gap_sec = 0.20;

    double header_pad_sec = 0.030;
    int demod_sps = 16;
    int max_sync_bit_errors = 4;
    double min_sync_correlation = 0.35;
    double payload_pad_sec = 0.010;
    int payload_timing_search_samples = 8;
    // Keep the strongest local timing hypotheses for CRC-aided fallback.
    int payload_timing_list_size = 3;
    int sync_physical_start_bit = 43; // MATLAB's one-based value
    double hop_sequence_tolerance_hz = 1000.0;

    [[nodiscard]] double header_duration() const { return header_bits / bit_rate; }
    [[nodiscard]] double payload_duration() const { return payload_fragment_bits / bit_rate; }
};

enum class HopType { Header, Payload };

struct Hop {
    std::size_t number = 0;
    double start_sec = 0;
    double end_sec = 0;
    double observed_start_sec = 0;
    double observed_end_sec = 0;
    double frequency_offset_hz = 0;
    // Nominal RF center generated from the decoded hopping sequence before
    // receiver-specific CFO/Doppler nuisance terms are applied.
    double theoretical_rf_hz = 0;
    double score_db = 0;
    HopType type = HopType::Payload;
};

struct Header {
    int payload_length = 0;
    int modulation_code = 0;
    int cr_code = 0;
    int grid_code = 0;
    bool hopping_enabled = false;
    int bandwidth_code = 0;
    int hop_sequence = 0;
    int sync_index = 0;
    int future_use = 0;
    int crc = 0;

    std::string modulation;
    std::string coding_rate;
    std::string grid;
    double bandwidth_khz = 0;
    int header_count = 0;
    int payload_coded_bits = 0;
    int expected_payload_hops = 0;
    int expected_total_hops = 0;

    bool crc_pass = false;
    std::uint8_t crc_received = 0;
    std::uint8_t crc_calculated = 0;
    double viterbi_cost = 0;
    int tail_biting_state = 0;
    int sync_mismatch = 0;
    double sync_correlation = 0;
    int bit_timing_phase = 0; // zero based
    int samples_per_bit = 0;
    double header_start_time = 0;
    double sync_start_time = 0;
    double residual_cfo_hz = 0;
    std::size_t header_hop_index = 0;
    double header_rf_hz = 0;
    int demod_polarity = 1;
};

struct FragmentInfo {
    int fragment = 0;
    std::size_t detected_hop = 0;
    double expected_start = 0;
    double rf_mhz = 0;
    int coded_bits = 0;
    int timing_adjust_samples = 0;
    double residual_cfo_hz = 0;
    double quality = 0;
    double guard1_soft = 0;
    double guard2_soft = 0;
};

struct Payload {
    std::vector<std::uint8_t> bytes;
    std::vector<std::uint8_t> whitened_bytes;
    bool crc_pass = false;
    std::uint16_t crc_received = 0;
    std::uint16_t crc_calculated = 0;
    double viterbi_cost = 0;
    bool tail_zero_pass = false;
    bool crc_aided_timing_recovery = false;
    int timing_candidates_tried = 1;
    int recovered_fragment = 0;
    int primary_timing_adjust_samples = 0;
    int recovered_timing_adjust_samples = 0;
    std::uint16_t primary_crc_received = 0;
    std::uint16_t primary_crc_calculated = 0;
    bool primary_tail_zero_pass = false;
    int base_input_bits = 0;
    int base_encoded_bits = 0;
    int punctured_bits = 0;
    std::vector<int> fragment_widths;
    std::vector<FragmentInfo> fragments;
    double last_header_start = 0;
    double first_payload_start = 0;
};

struct HopSequenceCheck {
    bool pass = false;
    int n_grid = 0;
    int polynomial = 0;
    int seed = 0;
    int initial_skip = 0;
    double grid_step_hz = 0;
    double common_offset_hz = 0;
    double doppler_rate_hz_per_sec = 0;
    double residual_rmse_hz = 0;
    double max_abs_residual_hz = 0;
};

struct DecodeResult {
    std::vector<Hop> hops;
    Header header;
    Payload payload;
    HopSequenceCheck hop_sequence;
};

struct SpectralCandidate {
    std::size_t frame_index = 0;
    std::size_t frame_start_sample = 0;
    std::size_t frame_end_sample = 0;
    double time_sec = 0;
    double duration_sec = 0;
    double frequency_offset_hz = 0;
    double score_db = 0;
    double power = 0;
    double noise_power = 0;
};

inline constexpr std::size_t kMaximumSpectralPeaksPerFrame = 64;
inline constexpr std::size_t kMaximumSpectralCandidateNfft = 1'048'576;
inline constexpr std::size_t kMaximumSpectralCandidateInputSamples = 10'000'000;
inline constexpr std::size_t kMaximumSpectralCandidateFrames = 4096;
inline constexpr std::size_t kMaximumSpectralCandidates = 200'000;
inline constexpr std::size_t kMaximumSpectralCandidateFftPoints = 67'108'864;

std::vector<Sample> read_cf32_le(
    const std::string& path,
    std::size_t maximum_samples = std::numeric_limits<std::size_t>::max());
void write_cf32_le(const std::string& path, const std::vector<Sample>& samples);
DecodeResult decode(const std::vector<Sample>& iq, const Config& cfg = {});
std::vector<SpectralCandidate> extract_spectral_candidates(
    const std::vector<Sample>& iq, const Config& cfg,
    std::size_t maximum_peaks_per_frame, double minimum_peak_separation_hz);

std::uint8_t crc8(const std::vector<int>& data_bits_32);
std::uint16_t crc16(const std::vector<std::uint8_t>& data);
std::vector<std::uint8_t> dewhiten(const std::vector<std::uint8_t>& whitened);
std::vector<std::size_t> payload_interleaver_positions(std::size_t n_bits);
std::vector<bool> payload_puncture_mask(std::size_t base_encoded_bits, int cr_code);
std::string hex_bytes(const std::vector<std::uint8_t>& bytes);

} // namespace lrfhss
