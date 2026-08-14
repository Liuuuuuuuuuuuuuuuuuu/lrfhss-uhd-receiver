#include "lrfhss/autotx_payload.hpp"
#include "lrfhss/burst_assembler.hpp"
#include "lrfhss/decoder.hpp"
#ifdef LRFHSS_HAVE_UHD
#include "lrfhss/uhd_source.hpp"
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <charconv>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <csignal>
#include <cstdlib>
#include <deque>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>

namespace {

std::atomic<bool> g_stop{false};
constexpr std::streamoff kMaximumCandidateJsonlBytes = 128LL * 1024 * 1024;

void signal_handler(int) { g_stop.store(true); }

std::size_t parse_size(const std::string& value, const char* option) {
    std::size_t parsed = 0;
    const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), parsed);
    if (error != std::errc{} || end != value.data() + value.size()) {
        throw std::runtime_error(std::string(option) + " requires an unsigned integer");
    }
    return parsed;
}

struct Options {
    std::string file;
    std::string save;
    std::string jsonl;
    std::string failure_dir;
    std::string save_first_valid;
    std::string candidate_jsonl;
    std::string candidate_baseline_jsonl;
    bool uhd = false;
    bool stream = false;
    bool fixed_windows = false;
    bool expect_autotx = false;
    std::string device = "type=b200";
    std::string antenna = "RX2";
    std::string images = "uhd_images";
    std::string phy_profile = "legacy";
    double rate = 2.5e6;
    double frequency = 923.2e6;
    double gain = 30;
    double duration = 2.0;
    double window_sec = 3.0;
    double step_sec = 1.5;
    double packetizer_end_silence_sec = 0.20;
    double packetizer_min_rms = 0.0;
    double detector_score_db = 35.0;
    double run_seconds = 0.0;
    int repeat = 1;
    int payload_timing_list_size = 3;
    std::size_t maximum_peaks_per_frame = 4;
    double minimum_peak_separation_hz = 150.0;
    std::size_t candidate_nfft = 32768;
    std::size_t candidate_step = 8192;
    std::size_t channel = 0;
    std::size_t queue_depth = 3;
};

void usage(const char* executable) {
    std::cout
        << "LR-FHSS C++/UHD receiver\n\n"
        << "Offline: " << executable << " --file capture.cf32 [--freq 923.2e6] [--rate 2.5e6]\n"
        << "Replay:  " << executable << " --file capture.cf32 --stream --expect-autotx\n"
        << "Window:  " << executable << " --uhd [--channel 0] [--duration 2] [--repeat 0]\n"
        << "Stream:  " << executable << " --uhd --stream --expect-autotx\n"
        << "          [--run-seconds 60] [--jsonl events.jsonl]\n"
        << "          [--packetizer-end-silence 0.20]\n"
        << "          [--packetizer-min-rms 0]\n"
        << "          [--detector-score-db 35]\n"
        << "          [--phy-profile legacy|rp002]\n"
        << "          [--payload-timing-list-size 3]\n"
        << "Candidate pool: " << executable
        << " --file shared.cf32 --candidate-jsonl candidates.jsonl\n"
        << "          [--maximum-peaks-per-frame 4 (1..64)]"
        << " [--minimum-peak-separation-hz 150]\n"
        << "          [--candidate-nfft 32768] [--candidate-step 8192]"
        << " [--candidate-baseline-jsonl baseline.jsonl]\n"
        << "          [--fixed-windows --window 3.5 --step 1.5]\n"
        << "          [--failure-dir failed_iq] [--queue-depth 3]\n\n"
        << "          [--save-first-valid baseline.cf32]\n\n"
        << "Continuous mode packetizes RF bursts by default; --fixed-windows keeps the legacy slicer.\n";
}

Options parse(int argc, char** argv) {
    Options options;
    auto value = [&](int& i) -> std::string {
        if (++i >= argc) throw std::runtime_error(std::string("missing value after ") + argv[i - 1]);
        return argv[i];
    };
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--file") options.file = value(i);
        else if (arg == "--save") options.save = value(i);
        else if (arg == "--jsonl") options.jsonl = value(i);
        else if (arg == "--failure-dir") options.failure_dir = value(i);
        else if (arg == "--save-first-valid") options.save_first_valid = value(i);
        else if (arg == "--candidate-jsonl") options.candidate_jsonl = value(i);
        else if (arg == "--candidate-baseline-jsonl") {
            options.candidate_baseline_jsonl = value(i);
        }
        else if (arg == "--uhd") options.uhd = true;
        else if (arg == "--stream") options.stream = true;
        else if (arg == "--fixed-windows") options.fixed_windows = true;
        else if (arg == "--expect-autotx") options.expect_autotx = true;
        else if (arg == "--device") options.device = value(i);
        else if (arg == "--antenna") options.antenna = value(i);
        else if (arg == "--images") options.images = value(i);
        else if (arg == "--phy-profile") options.phy_profile = value(i);
        else if (arg == "--rate") options.rate = std::stod(value(i));
        else if (arg == "--freq") options.frequency = std::stod(value(i));
        else if (arg == "--gain") options.gain = std::stod(value(i));
        else if (arg == "--channel") options.channel = static_cast<std::size_t>(std::stoul(value(i)));
        else if (arg == "--duration") options.duration = std::stod(value(i));
        else if (arg == "--window") options.window_sec = std::stod(value(i));
        else if (arg == "--step") options.step_sec = std::stod(value(i));
        else if (arg == "--packetizer-end-silence") {
            options.packetizer_end_silence_sec = std::stod(value(i));
        }
        else if (arg == "--packetizer-min-rms") options.packetizer_min_rms = std::stod(value(i));
        else if (arg == "--detector-score-db") options.detector_score_db = std::stod(value(i));
        else if (arg == "--run-seconds") options.run_seconds = std::stod(value(i));
        else if (arg == "--repeat") options.repeat = std::stoi(value(i));
        else if (arg == "--payload-timing-list-size") {
            options.payload_timing_list_size = std::stoi(value(i));
        }
        else if (arg == "--maximum-peaks-per-frame") {
            options.maximum_peaks_per_frame = parse_size(value(i), "--maximum-peaks-per-frame");
        }
        else if (arg == "--minimum-peak-separation-hz") {
            options.minimum_peak_separation_hz = std::stod(value(i));
        }
        else if (arg == "--candidate-nfft") {
            options.candidate_nfft = parse_size(value(i), "--candidate-nfft");
        }
        else if (arg == "--candidate-step") {
            options.candidate_step = parse_size(value(i), "--candidate-step");
        }
        else if (arg == "--queue-depth") options.queue_depth = std::stoul(value(i));
        else if (arg == "--help" || arg == "-h") { usage(argv[0]); std::exit(0); }
        else throw std::runtime_error("unknown option: " + arg);
    }
    if (options.file.empty() == !options.uhd) {
        throw std::runtime_error("select exactly one input: --file or --uhd");
    }
    if (options.window_sec <= 0 || options.step_sec <= 0 || options.step_sec > options.window_sec) {
        throw std::runtime_error("stream window/step must satisfy 0 < step <= window");
    }
    if (options.queue_depth == 0) throw std::runtime_error("--queue-depth must be positive");
    if (options.payload_timing_list_size <= 0) {
        throw std::runtime_error("--payload-timing-list-size must be positive");
    }
    if (!std::isfinite(options.rate) || options.rate <= 0 ||
        !std::isfinite(options.detector_score_db)) {
        throw std::runtime_error("candidate detector rate/score must be finite and valid");
    }
    if (options.maximum_peaks_per_frame == 0 ||
        options.maximum_peaks_per_frame > lrfhss::kMaximumSpectralPeaksPerFrame ||
        !std::isfinite(options.minimum_peak_separation_hz) ||
        options.minimum_peak_separation_hz < 0) {
        throw std::runtime_error("candidate peak limits are invalid");
    }
    if (!options.candidate_jsonl.empty() && (options.stream || options.file.empty())) {
        throw std::runtime_error("--candidate-jsonl requires --file without --stream");
    }
    if (!options.candidate_baseline_jsonl.empty() &&
        (options.candidate_jsonl.empty() ||
         options.candidate_baseline_jsonl == options.candidate_jsonl)) {
        throw std::runtime_error(
            "--candidate-baseline-jsonl requires a distinct --candidate-jsonl path");
    }
    if (options.candidate_nfft < 2 ||
        options.candidate_nfft > lrfhss::kMaximumSpectralCandidateNfft ||
        options.candidate_step == 0 ||
        options.candidate_step > options.candidate_nfft) {
        throw std::runtime_error("candidate FFT/step configuration is invalid");
    }
    if (options.packetizer_end_silence_sec <= 0.0) {
        throw std::runtime_error("--packetizer-end-silence must be positive");
    }
    if (options.packetizer_min_rms < 0.0) {
        throw std::runtime_error("--packetizer-min-rms must be non-negative");
    }
    if (options.phy_profile != "legacy" && options.phy_profile != "rp002") {
        throw std::runtime_error("--phy-profile must be legacy or rp002");
    }
    return options;
}

void write_candidates(const std::string& path,
                      const std::vector<lrfhss::SpectralCandidate>& candidates,
                      const lrfhss::Config& config, const Options& options,
                      std::size_t sample_count) {
    if (candidates.size() > lrfhss::kMaximumSpectralCandidates) {
        throw std::runtime_error("candidate JSONL exceeds candidate count limit");
    }
    const auto finite_candidate = [](const lrfhss::SpectralCandidate& candidate) {
        return std::isfinite(candidate.time_sec) && std::isfinite(candidate.duration_sec) &&
               std::isfinite(candidate.frequency_offset_hz) &&
               std::isfinite(candidate.score_db) && std::isfinite(candidate.power) &&
               std::isfinite(candidate.noise_power);
    };
    if (!std::all_of(candidates.begin(), candidates.end(), finite_candidate)) {
        throw std::runtime_error("candidate JSONL contains non-finite values");
    }
    std::ostringstream output;
    const auto check_output = [&output] {
        const auto position = output.tellp();
        if (!output || position < 0 || position > kMaximumCandidateJsonlBytes) {
            throw std::runtime_error("candidate JSONL exceeds 128 MiB output limit");
        }
    };
    output << std::setprecision(15)
           << "{\"type\":\"metadata\",\"schema\":\"lrfhss-shared-candidates-v1\""
           << ",\"sample_rate_hz\":" << config.sample_rate
           << ",\"sample_count\":" << sample_count
           << ",\"detector_nfft\":" << config.detector_nfft
           << ",\"detector_step\":" << config.detector_step
           << ",\"detector_score_db\":" << config.detector_score_db
           << ",\"maximum_peaks_per_frame\":" << options.maximum_peaks_per_frame
           << ",\"minimum_peak_separation_hz\":"
           << options.minimum_peak_separation_hz
           << ",\"uses_global_silence\":false"
           << ",\"uses_cfo_as_identity\":false"
           << ",\"uses_application_truth\":false}\n";
    check_output();
    for (const auto& candidate : candidates) {
        output << "{\"type\":\"spectral_candidate\""
               << ",\"frame_index\":" << candidate.frame_index
               << ",\"frame_start_sample\":" << candidate.frame_start_sample
               << ",\"frame_end_sample\":" << candidate.frame_end_sample
               << ",\"time_sec\":" << candidate.time_sec
               << ",\"duration_sec\":" << candidate.duration_sec
               << ",\"frequency_offset_hz\":" << candidate.frequency_offset_hz
               << ",\"score_db\":" << candidate.score_db
               << ",\"power\":" << candidate.power
               << ",\"noise_power\":" << candidate.noise_power << "}\n";
        check_output();
    }
    const auto contents = output.str();
    const auto final_path = std::filesystem::path(path);
    auto temporary_template = (
        final_path.parent_path() / ("." + final_path.filename().string() + ".tmp.XXXXXX")
    ).string();
    std::vector<char> temporary_buffer(temporary_template.begin(), temporary_template.end());
    temporary_buffer.push_back('\0');
    const int descriptor = ::mkstemp(temporary_buffer.data());
    if (descriptor < 0) {
        throw std::runtime_error("cannot open candidate JSONL output: " + path);
    }
    const auto temporary = std::filesystem::path(temporary_buffer.data());
    std::FILE* destination = ::fdopen(descriptor, "wb");
    if (!destination) {
        ::close(descriptor);
        std::filesystem::remove(temporary);
        throw std::runtime_error("cannot open candidate JSONL output: " + path);
    }
    const bool write_failed = std::fwrite(contents.data(), 1, contents.size(), destination) !=
                                  contents.size() ||
                              std::fflush(destination) != 0 ||
                              ::fsync(::fileno(destination)) != 0;
    const bool close_failed = std::fclose(destination) != 0;
    if (write_failed || close_failed) {
        std::filesystem::remove(temporary);
        throw std::runtime_error("failed while writing candidate JSONL output: " + path);
    }
    std::error_code rename_error;
    std::filesystem::rename(temporary, final_path, rename_error);
    if (rename_error) {
        std::filesystem::remove(temporary);
        throw std::runtime_error(
            "cannot replace candidate JSONL output: " + path + ": " + rename_error.message());
    }
    std::cout << "candidate pool: " << candidates.size() << " unresolved peaks -> " << path
              << '\n';
}

void print_result(const lrfhss::DecodeResult& result) {
    const auto& header = result.header;
    const auto& payload = result.payload;
    std::cout << "\n===== LR-FHSS decode =====\n"
              << "Detected hops      : " << result.hops.size() << '\n'
              << "Header CRC-8       : " << (header.crc_pass ? "PASS" : "FAIL")
              << " (RX=0x" << std::hex << std::uppercase << static_cast<int>(header.crc_received)
              << ", calc=0x" << static_cast<int>(header.crc_calculated) << std::dec << ")\n"
              << "Sync bit errors    : " << header.sync_mismatch << " / 32\n"
              << "Payload length     : " << header.payload_length << " bytes\n"
              << "CR                 : " << header.coding_rate << '\n'
              << "Grid               : " << header.grid << '\n'
              << "BW                 : " << header.bandwidth_khz << " kHz\n"
              << "Hop sequence ID    : " << header.hop_sequence << " (0x" << std::hex
              << std::uppercase << header.hop_sequence << std::dec << ")\n"
              << "Header replicas    : " << header.header_count << '\n'
              << "Payload fragments  : " << header.expected_payload_hops << '\n'
              << "Payload CRC-16     : " << (payload.crc_pass ? "PASS" : "FAIL")
              << " (RX=0x" << std::hex << std::setw(4) << std::setfill('0') << payload.crc_received
              << ", calc=0x" << std::setw(4) << payload.crc_calculated << std::dec << ")\n"
              << "Payload timing     : "
              << (payload.crc_aided_timing_recovery ? "CRC-aided recovery" : "primary")
              << " (candidates tried " << payload.timing_candidates_tried;
    if (payload.crc_aided_timing_recovery) {
        std::cout << ", fragment " << payload.recovered_fragment
                  << ", delta " << payload.primary_timing_adjust_samples
                  << " -> " << payload.recovered_timing_adjust_samples
                  << ", primary CRC RX=0x" << std::hex << std::uppercase
                  << std::setw(4) << std::setfill('0') << payload.primary_crc_received
                  << " calc=0x" << std::setw(4) << payload.primary_crc_calculated
                  << std::dec;
    }
    std::cout << ")\n"
              << "Hop sequence       : " << (result.hop_sequence.pass ? "PASS" : "FAIL")
              << " (max residual " << std::fixed << std::setprecision(1)
              << result.hop_sequence.max_abs_residual_hz << " Hz, Doppler rate "
              << result.hop_sequence.doppler_rate_hz_per_sec << " Hz/s)\n"
              << "Decoded payload    : " << lrfhss::hex_bytes(payload.bytes) << "\n\n";
}

#ifdef LRFHSS_HAVE_UHD

struct WorkItem {
    std::uint64_t start_sample = 0;
    std::vector<lrfhss::Sample> samples;
    double detector_peak_score_db = 0.0;
};

struct SessionStats {
    std::set<std::uint32_t> sequences;
    std::uint32_t minimum = std::numeric_limits<std::uint32_t>::max();
    std::uint32_t maximum = 0;
};

class StreamVerifier {
 public:
    StreamVerifier(const Options& options, double rate)
        : options_(options), rate_(rate) {
        if (!options.jsonl.empty()) {
            json_.open(options.jsonl, std::ios::out | std::ios::trunc);
            if (!json_) throw std::runtime_error("cannot open JSONL output: " + options.jsonl);
            // Frequency-separation and timing analyses operate below 1 kHz / 1 ms.
            // The iostream default of six significant digits would round a
            // 923 MHz RF center to roughly 1 kHz and destroy collision truth.
            json_ << std::setprecision(15);
        }
        if (!options.failure_dir.empty()) std::filesystem::create_directories(options.failure_dir);
    }

    void process(const WorkItem& item, const lrfhss::Config& config) {
        ++decode_attempts_;
        double power_sum = 0.0;
        double power_max = 0.0;
        for (const auto sample : item.samples) {
            const double power = std::norm(sample);
            power_sum += power;
            power_max = std::max(power_max, power);
        }
        const double burst_rms = item.samples.empty()
                                     ? 0.0
                                     : std::sqrt(power_sum / item.samples.size());
        const double burst_peak = std::sqrt(power_max);
        try {
            const auto decoded = lrfhss::decode(item.samples, config);
            if (!decoded.header.crc_pass || !decoded.payload.crc_pass ||
                !decoded.hop_sequence.pass) {
                ++phy_failures_;
                std::cout << "PHY REJECT sample=" << item.start_sample
                          << " sample_time=" << std::fixed << std::setprecision(3)
                          << static_cast<double>(item.start_sample) / rate_ << "s"
                          << " burst_duration=" << item.samples.size() / rate_ << "s"
                          << " detected_hops=" << decoded.hops.size()
                          << " header_crc=" << (decoded.header.crc_pass ? "PASS" : "FAIL")
                          << " payload_crc=" << (decoded.payload.crc_pass ? "PASS" : "FAIL")
                          << " hop_sequence=" << (decoded.hop_sequence.pass ? "PASS" : "FAIL")
                          << " header_cfo=" << std::setprecision(1)
                          << decoded.header.residual_cfo_hz << "Hz"
                          << " hop_residual=" << std::setprecision(1)
                          << decoded.hop_sequence.max_abs_residual_hz << "Hz"
                          << " doppler_rate="
                          << decoded.hop_sequence.doppler_rate_hz_per_sec << "Hz/s\n";
                if (json_) {
                    json_ << "{\"type\":\"phy_reject\""
                          << ",\"channel\":" << options_.channel
                          << ",\"window_start_sample\":" << item.start_sample
                          << ",\"burst_sample_count\":" << item.samples.size()
                          << ",\"burst_duration_sec\":" << item.samples.size() / rate_
                          << ",\"detected_hops\":" << decoded.hops.size()
                          << ",\"header_hop_sequence\":"
                          << decoded.header.hop_sequence
                          << ",\"header_expected_total_hops\":"
                          << decoded.header.expected_total_hops
                          << ",\"header_crc_pass\":"
                          << (decoded.header.crc_pass ? "true" : "false")
                          << ",\"payload_crc_pass\":"
                          << (decoded.payload.crc_pass ? "true" : "false")
                          << ",\"hop_sequence_pass\":"
                          << (decoded.hop_sequence.pass ? "true" : "false")
                          << ",\"header_crc_received\":"
                          << static_cast<unsigned>(decoded.header.crc_received)
                          << ",\"header_crc_calculated\":"
                          << static_cast<unsigned>(decoded.header.crc_calculated)
                          << ",\"payload_crc_received\":"
                          << decoded.payload.crc_received
                          << ",\"payload_crc_calculated\":"
                          << decoded.payload.crc_calculated
                          << ",\"header_residual_cfo_hz\":"
                          << decoded.header.residual_cfo_hz
                          << ",\"hop_residual_hz\":"
                          << decoded.hop_sequence.max_abs_residual_hz
                          << ",\"detector_peak_score_db\":"
                          << item.detector_peak_score_db
                          << ",\"burst_rms\":" << burst_rms
                          << ",\"burst_peak\":" << burst_peak
                          << ",\"doppler_rate_hz_per_sec\":"
                          << decoded.hop_sequence.doppler_rate_hz_per_sec
                          << "}\n" << std::flush;
                }
                write_failure(item, "phy");
                return;
            }
            ++phy_valid_;
            if (decoded.payload.crc_aided_timing_recovery) {
                ++crc_aided_recoveries_;
            }
            const auto app = lrfhss::parse_autotx_payload(decoded.payload.bytes);
            if (!app.valid) {
                ++application_failures_;
                std::cout << "PHY PASS, application payload FAIL: " << app.error << '\n';
                write_failure(item, "application");
                return;
            }
            if (app.has_tx_profile && app.hop_sequence != decoded.header.hop_sequence) {
                ++application_failures_;
                std::cout << "PHY PASS, application/header hop mismatch: payload="
                          << app.hop_sequence << " header=" << decoded.header.hop_sequence << '\n';
                write_failure(item, "application-hop");
                return;
            }

            if (!saved_first_valid_ && !options_.save_first_valid.empty()) {
                const auto path = std::filesystem::path(options_.save_first_valid);
                if (!path.parent_path().empty()) {
                    std::filesystem::create_directories(path.parent_path());
                }
                lrfhss::write_cf32_le(path.string(), item.samples);
                saved_first_valid_ = true;
                std::cout << "saved first valid burst: " << path << '\n';
            }

            const auto session_key = std::make_pair(app.device_id, app.session_id);
            auto& session = sessions_[session_key];
            const bool inserted = session.sequences.insert(app.sequence).second;
            if (inserted) {
                ++unique_packets_;
                session.minimum = std::min(session.minimum, app.sequence);
                session.maximum = std::max(session.maximum, app.sequence);
            } else {
                ++duplicates_;
            }
            const double sample_time = static_cast<double>(item.start_sample) / rate_;
            std::cout << "packet " << (inserted ? "UNIQUE" : "DUP")
                      << " device=" << app.device_id
                      << " session=0x" << std::hex << std::uppercase << app.session_id << std::dec
                      << " seq=" << app.sequence
                      << " tx_tick_ms=" << app.tx_tick_ms
                      << " hop_id=" << decoded.header.hop_sequence;
            if (app.has_tx_profile) {
                std::cout << " gap_after_ms=" << app.gap_after_ms;
            }
            if (decoded.payload.crc_aided_timing_recovery) {
                std::cout << " timing_recovery=crc_aided"
                          << " timing_candidates=" << decoded.payload.timing_candidates_tried
                          << " recovered_fragment=" << decoded.payload.recovered_fragment
                          << " timing_delta=" << decoded.payload.primary_timing_adjust_samples
                          << "->" << decoded.payload.recovered_timing_adjust_samples;
                write_failure(item, "timing-recovered");
            }
            std::cout << " sample_time=" << std::fixed << std::setprecision(3) << sample_time << "s"
                      << " burst_rms=" << std::setprecision(6) << burst_rms
                      << " detector_peak=" << std::setprecision(1)
                      << item.detector_peak_score_db << "dB"
                      << " hop_residual=" << std::setprecision(1)
                      << decoded.hop_sequence.max_abs_residual_hz << "Hz"
                      << " doppler_rate="
                      << decoded.hop_sequence.doppler_rate_hz_per_sec << "Hz/s\n";
            if (json_) {
                json_ << "{\"type\":\"packet\",\"unique\":" << (inserted ? "true" : "false")
                      << ",\"channel\":" << options_.channel
                      << ",\"window_start_sample\":" << item.start_sample
                      << ",\"burst_sample_count\":" << item.samples.size()
                      << ",\"burst_duration_sec\":" << item.samples.size() / rate_
                      << ",\"device\":\"" << app.device_id << "\""
                      << ",\"session_id\":" << app.session_id
                      << ",\"sequence\":" << app.sequence
                      << ",\"tx_tick_ms\":" << app.tx_tick_ms
                      << ",\"hop_sequence\":" << decoded.header.hop_sequence;
                if (app.has_tx_profile) {
                    json_ << ",\"payload_hop_sequence\":" << app.hop_sequence
                          << ",\"gap_after_ms\":" << app.gap_after_ms;
                }
                json_
                      << ",\"payload_crc16\":true,\"application_crc32c\":true"
                      << ",\"crc_aided_timing_recovery\":"
                      << (decoded.payload.crc_aided_timing_recovery ? "true" : "false")
                      << ",\"timing_candidates_tried\":"
                      << decoded.payload.timing_candidates_tried;
                if (decoded.payload.crc_aided_timing_recovery) {
                    json_ << ",\"recovered_fragment\":"
                          << decoded.payload.recovered_fragment
                          << ",\"primary_timing_adjust_samples\":"
                          << decoded.payload.primary_timing_adjust_samples
                          << ",\"recovered_timing_adjust_samples\":"
                          << decoded.payload.recovered_timing_adjust_samples
                          << ",\"primary_crc_received\":"
                          << decoded.payload.primary_crc_received
                          << ",\"primary_crc_calculated\":"
                          << decoded.payload.primary_crc_calculated
                          << ",\"primary_tail_zero_pass\":"
                          << (decoded.payload.primary_tail_zero_pass ? "true" : "false");
                }
                json_
                      << ",\"hop_residual_hz\":" << decoded.hop_sequence.max_abs_residual_hz
                      << ",\"hop_common_offset_hz\":"
                      << decoded.hop_sequence.common_offset_hz
                      << ",\"header_start_sec\":"
                      << decoded.header.header_start_time
                      << ",\"header_count\":" << decoded.header.header_count
                      << ",\"expected_payload_hops\":"
                      << decoded.header.expected_payload_hops
                      << ",\"expected_total_hops\":"
                      << decoded.header.expected_total_hops
                      << ",\"grid_code\":" << decoded.header.grid_code
                      << ",\"bandwidth_code\":" << decoded.header.bandwidth_code
                      << ",\"hopping_enabled\":"
                      << (decoded.header.hopping_enabled ? "true" : "false")
                      << ",\"header_residual_cfo_hz\":"
                      << decoded.header.residual_cfo_hz
                      << ",\"detector_peak_score_db\":"
                      << item.detector_peak_score_db
                      << ",\"burst_rms\":" << burst_rms
                      << ",\"burst_peak\":" << burst_peak
                      << ",\"doppler_rate_hz_per_sec\":"
                      << decoded.hop_sequence.doppler_rate_hz_per_sec
                      << ",\"hops\":[";
                for (std::size_t hop_index = 0; hop_index < decoded.hops.size(); ++hop_index) {
                    const auto& hop = decoded.hops[hop_index];
                    const double observed_center_sec =
                        0.5 * (hop.observed_start_sec + hop.observed_end_sec);
                    const double modeled_rf_hz = hop.theoretical_rf_hz +
                        decoded.hop_sequence.common_offset_hz +
                        decoded.hop_sequence.doppler_rate_hz_per_sec * observed_center_sec;
                    if (hop_index != 0) json_ << ',';
                    json_ << "{\"number\":" << hop.number
                          << ",\"type\":\""
                          << (hop.type == lrfhss::HopType::Header ? "header" : "payload")
                          << "\",\"start_sec\":" << hop.start_sec
                          << ",\"end_sec\":" << hop.end_sec
                          << ",\"observed_start_sec\":" << hop.observed_start_sec
                          << ",\"observed_end_sec\":" << hop.observed_end_sec
                          << ",\"theoretical_rf_hz\":" << hop.theoretical_rf_hz
                          << ",\"modeled_rf_hz\":" << modeled_rf_hz
                          << ",\"observed_rf_hz\":"
                          << config.center_frequency + hop.frequency_offset_hz
                          << ",\"score_db\":" << hop.score_db << '}';
                }
                json_ << "]}\n" << std::flush;
            }
        } catch (const std::exception& error) {
            ++decode_failures_;
            const std::string message = error.what();
            if (message.find("no LR-FHSS-like signal") == std::string::npos) {
                std::cerr << "decode window at sample " << item.start_sample
                          << " failed: " << message << '\n';
                write_failure(item, "decode");
            }
        }
    }

    void add_dropped_window() { dropped_windows_.fetch_add(1, std::memory_order_relaxed); }

    void summary(const lrfhss::UhdStreamStats& uhd, double elapsed) {
        std::uint64_t missing_within_observed_ranges = 0;
        for (const auto& [key, session] : sessions_) {
            if (session.sequences.empty()) continue;
            const auto range = static_cast<std::uint64_t>(session.maximum) - session.minimum + 1U;
            const auto missing = range - session.sequences.size();
            missing_within_observed_ranges += missing;
            std::cout << "session device=" << key.first << " id=0x" << std::hex << std::uppercase
                      << key.second << std::dec << " first=" << session.minimum
                      << " last=" << session.maximum << " unique=" << session.sequences.size()
                      << " missing_inside=" << missing << '\n';
        }
        const double gross_bps = elapsed > 0 ? unique_packets_ * 32.0 * 8.0 / elapsed : 0.0;
        const double test_data_bps = elapsed > 0 ? unique_packets_ * 12.0 * 8.0 / elapsed : 0.0;
        std::cout << "\n===== continuous summary =====\n"
                  << "elapsed                 : " << std::fixed << std::setprecision(3) << elapsed << " s\n"
                  << "received samples         : " << uhd.received_samples << '\n'
                  << "UHD overflows/timeouts   : " << uhd.overflow_events << " / " << uhd.timeout_events << '\n'
                  << "decode attempts/failures : " << decode_attempts_ << " / " << decode_failures_ << '\n'
                  << "PHY valid                : " << phy_valid_ << '\n'
                  << "PHY rejected             : " << phy_failures_ << '\n'
                  << "payload timing list size : " << options_.payload_timing_list_size << '\n'
                  << "CRC-aided timing recovery: " << crc_aided_recoveries_ << '\n'
                  << "application valid unique : " << unique_packets_ << '\n'
                  << "duplicates               : " << duplicates_ << '\n'
                  << "application failures     : " << application_failures_ << '\n'
                  << "dropped decode windows   : " << dropped_windows_.load() << '\n'
                  << "missing inside ranges    : " << missing_within_observed_ranges << '\n'
                  << "gross app goodput        : " << std::setprecision(1) << gross_bps << " bit/s\n"
                  << "deterministic data rate  : " << test_data_bps << " bit/s\n";
        if (json_) {
            json_ << "{\"type\":\"summary\",\"elapsed_sec\":" << elapsed
                  << ",\"received_samples\":" << uhd.received_samples
                  << ",\"uhd_overflows\":" << uhd.overflow_events
                  << ",\"uhd_timeouts\":" << uhd.timeout_events
                  << ",\"decode_attempts\":" << decode_attempts_
                  << ",\"decode_failures\":" << decode_failures_
                  << ",\"phy_valid\":" << phy_valid_
                  << ",\"phy_rejected\":" << phy_failures_
                  << ",\"payload_timing_list_size\":"
                  << options_.payload_timing_list_size
                  << ",\"crc_aided_timing_recoveries\":" << crc_aided_recoveries_
                  << ",\"unique_packets\":" << unique_packets_
                  << ",\"duplicates\":" << duplicates_
                  << ",\"application_failures\":" << application_failures_
                  << ",\"dropped_windows\":" << dropped_windows_.load()
                  << ",\"missing_inside_ranges\":" << missing_within_observed_ranges
                  << ",\"gross_app_goodput_bps\":" << gross_bps << "}\n";
        }
        if (options_.expect_autotx && unique_packets_ == 0) {
            throw std::runtime_error("no valid autonomous payload was decoded");
        }
    }

 private:
    void write_failure(const WorkItem& item, const std::string& kind) {
        if (options_.failure_dir.empty()) return;
        const auto path = std::filesystem::path(options_.failure_dir) /
            (kind + "_sample_" + std::to_string(item.start_sample) + ".cf32");
        lrfhss::write_cf32_le(path.string(), item.samples);
    }

    const Options& options_;
    double rate_;
    std::ofstream json_;
    std::map<std::pair<char, std::uint32_t>, SessionStats> sessions_;
    std::uint64_t decode_attempts_ = 0;
    std::uint64_t decode_failures_ = 0;
    std::uint64_t phy_failures_ = 0;
    std::uint64_t phy_valid_ = 0;
    std::uint64_t crc_aided_recoveries_ = 0;
    std::uint64_t application_failures_ = 0;
    std::uint64_t unique_packets_ = 0;
    std::uint64_t duplicates_ = 0;
    bool saved_first_valid_ = false;
    std::atomic<std::uint64_t> dropped_windows_{0};
};

int run_stream(const Options& options, const lrfhss::Config& decoder_config) {
    lrfhss::UhdCaptureConfig capture;
    capture.device_args = options.device;
    capture.antenna = options.antenna;
    capture.sample_rate = options.rate;
    capture.center_frequency = options.frequency;
    capture.gain_db = options.gain;
    capture.channel = options.channel;
    lrfhss::UhdRxStream stream(capture);

    const auto rate = stream.actual_rate();
    auto effective_decoder_config = decoder_config;
    effective_decoder_config.sample_rate = rate;
    const auto window_samples = static_cast<std::uint64_t>(rate * options.window_sec);
    const auto step_samples = static_cast<std::uint64_t>(rate * options.step_sec);
    if (window_samples == 0 || step_samples == 0) throw std::runtime_error("invalid stream sample counts");

    StreamVerifier verifier(options, rate);
    std::mutex mutex;
    std::condition_variable ready;
    std::deque<WorkItem> queue;
    bool producer_done = false;
    std::exception_ptr worker_error;

    auto enqueue = [&](WorkItem item) {
        std::lock_guard lock(mutex);
        if (queue.size() >= options.queue_depth) {
            verifier.add_dropped_window();
        } else {
            queue.push_back(std::move(item));
            ready.notify_one();
        }
    };

    std::thread worker([&] {
        try {
            while (true) {
                WorkItem item;
                {
                    std::unique_lock lock(mutex);
                    ready.wait(lock, [&] { return producer_done || !queue.empty(); });
                    if (queue.empty() && producer_done) break;
                    item = std::move(queue.front());
                    queue.pop_front();
                }
                verifier.process(item, effective_decoder_config);
            }
        } catch (...) {
            worker_error = std::current_exception();
            g_stop.store(true);
        }
    });

    std::vector<lrfhss::Sample> chunk(stream.max_samples());
    std::vector<lrfhss::Sample> history;
    if (options.fixed_windows) {
        history.reserve(static_cast<std::size_t>(window_samples + 2 * stream.max_samples()));
    }
    std::uint64_t history_start = 0;
    std::uint64_t total_samples = 0;
    std::uint64_t next_window_end = window_samples;
    std::optional<lrfhss::SpectralBurstAssembler> assembler;
    if (!options.fixed_windows) {
        lrfhss::BurstAssemblerConfig packetizer;
        packetizer.sample_rate = rate;
        packetizer.detector_nfft = effective_decoder_config.detector_nfft;
        packetizer.detector_step = effective_decoder_config.detector_step;
        packetizer.detector_score_db = effective_decoder_config.detector_score_db;
        packetizer.detector_min_rms = options.packetizer_min_rms;
        packetizer.end_silence_sec = options.packetizer_end_silence_sec;
        assembler.emplace(packetizer);
        std::cerr << "UHD packetizer: spectral bursts, pre/post guard=60 ms, end silence="
                  << options.packetizer_end_silence_sec * 1000.0 << " ms, min RMS="
                  << options.packetizer_min_rms << "\n";
    } else {
        std::cerr << "UHD packetizer: fixed windows " << options.window_sec
                  << " s / step " << options.step_sec << " s\n";
    }
    const auto started = std::chrono::steady_clock::now();

    try {
        while (!g_stop.load()) {
            if (options.run_seconds > 0) {
                const auto elapsed = std::chrono::duration<double>(
                    std::chrono::steady_clock::now() - started).count();
                if (elapsed >= options.run_seconds) break;
            }
            const auto count = stream.receive(chunk.data(), chunk.size(), 1.0);
            if (count == 0) continue;
            if (!options.fixed_windows) {
                auto bursts = assembler->push(
                    std::span<const lrfhss::Sample>(chunk.data(), count));
                for (auto& burst : bursts) {
                    enqueue(WorkItem{burst.start_sample, std::move(burst.samples),
                                     burst.peak_score_db});
                }
            } else {
                history.insert(history.end(), chunk.begin(),
                               chunk.begin() + static_cast<std::ptrdiff_t>(count));
                total_samples += count;
                while (total_samples >= next_window_end) {
                    const auto begin_sample = next_window_end - window_samples;
                    const auto offset = begin_sample - history_start;
                    WorkItem item;
                    item.start_sample = begin_sample;
                    item.samples.assign(
                        history.begin() + static_cast<std::ptrdiff_t>(offset),
                        history.begin() + static_cast<std::ptrdiff_t>(offset + window_samples));
                    enqueue(std::move(item));
                    next_window_end += step_samples;
                }

                const auto keep_from = next_window_end > window_samples
                                           ? next_window_end - window_samples
                                           : 0;
                if (keep_from > history_start) {
                    const auto erase_count = std::min<std::uint64_t>(
                        keep_from - history_start, history.size());
                    history.erase(history.begin(),
                                  history.begin() + static_cast<std::ptrdiff_t>(erase_count));
                    history_start += erase_count;
                }
            }
        }
    } catch (...) {
        stream.stop();
        {
            std::lock_guard lock(mutex);
            producer_done = true;
        }
        ready.notify_all();
        worker.join();
        throw;
    }

    stream.stop();
    if (assembler) {
        for (auto& burst : assembler->flush()) {
            enqueue(WorkItem{burst.start_sample, std::move(burst.samples),
                             burst.peak_score_db});
        }
    }
    {
        std::lock_guard lock(mutex);
        producer_done = true;
    }
    ready.notify_all();
    worker.join();
    if (worker_error) std::rethrow_exception(worker_error);
    const auto elapsed = std::chrono::duration<double>(
        std::chrono::steady_clock::now() - started).count();
    verifier.summary(stream.stats(), elapsed);
    return 0;
}

int run_file_stream(const Options& options, const lrfhss::Config& decoder_config) {
    if (options.fixed_windows) {
        throw std::runtime_error("offline --stream currently supports spectral packetization only");
    }
    static_assert(sizeof(lrfhss::Sample) == 2 * sizeof(float));
    std::ifstream input(options.file, std::ios::binary);
    if (!input) throw std::runtime_error("cannot open IQ file: " + options.file);

    auto effective_decoder_config = decoder_config;
    effective_decoder_config.sample_rate = options.rate;
    StreamVerifier verifier(options, options.rate);
    lrfhss::BurstAssemblerConfig packetizer;
    packetizer.sample_rate = options.rate;
    packetizer.detector_nfft = effective_decoder_config.detector_nfft;
    packetizer.detector_step = effective_decoder_config.detector_step;
    packetizer.detector_score_db = effective_decoder_config.detector_score_db;
    packetizer.detector_min_rms = options.packetizer_min_rms;
    packetizer.end_silence_sec = options.packetizer_end_silence_sec;
    lrfhss::SpectralBurstAssembler assembler(packetizer);
    std::cerr << "file packetizer: spectral bursts, pre/post guard=60 ms, end silence="
              << options.packetizer_end_silence_sec * 1000.0 << " ms, min RMS="
              << options.packetizer_min_rms << "\n";

    constexpr std::size_t chunk_samples = 262144;
    std::vector<lrfhss::Sample> chunk(chunk_samples);
    std::uint64_t total_samples = 0;
    while (!g_stop.load()) {
        input.read(reinterpret_cast<char*>(chunk.data()),
                   static_cast<std::streamsize>(chunk.size() * sizeof(lrfhss::Sample)));
        const auto byte_count = input.gcount();
        if (byte_count < 0 || byte_count % static_cast<std::streamsize>(sizeof(lrfhss::Sample)) != 0) {
            throw std::runtime_error("IQ file ends with a partial complex-float sample");
        }
        const auto count = static_cast<std::size_t>(byte_count) / sizeof(lrfhss::Sample);
        if (count == 0) break;
        total_samples += count;
        auto bursts = assembler.push(
            std::span<const lrfhss::Sample>(chunk.data(), count));
        for (auto& burst : bursts) {
            verifier.process(WorkItem{burst.start_sample, std::move(burst.samples),
                                      burst.peak_score_db},
                             effective_decoder_config);
        }
    }
    if (input.bad()) throw std::runtime_error("error while reading IQ file: " + options.file);
    for (auto& burst : assembler.flush()) {
        verifier.process(WorkItem{burst.start_sample, std::move(burst.samples),
                                  burst.peak_score_db},
                         effective_decoder_config);
    }
    lrfhss::UhdStreamStats offline_stats;
    offline_stats.received_samples = total_samples;
    const double capture_duration = static_cast<double>(total_samples) / options.rate;
    verifier.summary(offline_stats, capture_duration);
    return 0;
}

#endif

} // namespace

int main(int argc, char** argv) {
    try {
        const auto options = parse(argc, argv);
        std::signal(SIGINT, signal_handler);
        std::signal(SIGTERM, signal_handler);
        if (!options.images.empty() && std::filesystem::is_directory(options.images)) {
            const auto absolute = std::filesystem::absolute(options.images).string();
            ::setenv("UHD_IMAGES_DIR", absolute.c_str(), 0);
        }

        lrfhss::Config config;
        config.sample_rate = options.rate;
        config.center_frequency = options.frequency;
        config.payload_timing_list_size = options.payload_timing_list_size;
        config.detector_score_db = options.detector_score_db;
        if (!options.candidate_jsonl.empty()) {
            config.detector_nfft = options.candidate_nfft;
            config.detector_step = options.candidate_step;
        }
        config.sync_word = options.phy_profile == "rp002" ? 0x2C0F7995U : 0x12AD101BU;

        if (options.stream) {
#ifdef LRFHSS_HAVE_UHD
            return options.uhd ? run_stream(options, config)
                               : run_file_stream(options, config);
#else
            throw std::runtime_error("this build does not include UHD support");
#endif
        }

        int iteration = 0;
        do {
            ++iteration;
            std::vector<lrfhss::Sample> samples;
            if (!options.file.empty()) {
                samples = lrfhss::read_cf32_le(
                    options.file, options.candidate_jsonl.empty()
                                      ? std::numeric_limits<std::size_t>::max()
                                      : lrfhss::kMaximumSpectralCandidateInputSamples);
            } else {
#ifdef LRFHSS_HAVE_UHD
                lrfhss::UhdCaptureConfig capture;
                capture.device_args = options.device;
                capture.antenna = options.antenna;
                capture.sample_rate = options.rate;
                capture.center_frequency = options.frequency;
                capture.gain_db = options.gain;
                capture.duration_sec = options.duration;
                capture.channel = options.channel;
                std::cerr << "capture window " << iteration << " ...\n";
                samples = lrfhss::capture_uhd(capture);
#else
                throw std::runtime_error("this build does not include UHD support");
#endif
            }
            std::cerr << "processing " << samples.size() << " complex samples\n";
            if (!options.save.empty()) lrfhss::write_cf32_le(options.save, samples);
            if (!options.candidate_jsonl.empty()) {
                const auto candidates = lrfhss::extract_spectral_candidates(
                    samples, config, options.maximum_peaks_per_frame,
                    options.minimum_peak_separation_hz);
                const auto baseline = options.candidate_baseline_jsonl.empty()
                                          ? std::vector<lrfhss::SpectralCandidate>{}
                                          : lrfhss::extract_spectral_candidates(
                                                samples, config, 1,
                                                options.minimum_peak_separation_hz);
                write_candidates(options.candidate_jsonl, candidates, config, options,
                                 samples.size());
                if (!options.candidate_baseline_jsonl.empty()) {
                    auto baseline_options = options;
                    baseline_options.maximum_peaks_per_frame = 1;
                    write_candidates(options.candidate_baseline_jsonl, baseline, config,
                                     baseline_options, samples.size());
                }
                return 0;
            }
            try {
                const auto result = lrfhss::decode(samples, config);
                print_result(result);
                if (options.expect_autotx) {
                    if (!result.header.crc_pass || !result.payload.crc_pass ||
                        !result.hop_sequence.pass) {
                        throw std::runtime_error("PHY validation failed");
                    }
                    const auto app = lrfhss::parse_autotx_payload(result.payload.bytes);
                    if (!app.valid) throw std::runtime_error("application payload failed: " + app.error);
                }
            } catch (const std::exception& error) {
                std::cerr << "window " << iteration << " did not decode: " << error.what() << '\n';
                if (!options.uhd || options.repeat == 1) throw;
            }
            if (!options.uhd) break;
        } while (!g_stop.load() && (options.repeat == 0 || iteration < options.repeat));
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "error: " << error.what() << '\n';
        return 1;
    }
}
