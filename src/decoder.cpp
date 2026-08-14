#include "lrfhss/decoder.hpp"

#include <fftw3.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <iomanip>
#include <limits>
#include <numeric>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace lrfhss {
namespace {

constexpr double kPi = 3.141592653589793238462643383279502884;
constexpr double kInf = 1e30;

template <typename T>
T median(std::vector<T> values) {
    if (values.empty()) throw std::runtime_error("median of empty vector");
    const auto mid = values.begin() + static_cast<std::ptrdiff_t>(values.size() / 2);
    std::nth_element(values.begin(), mid, values.end());
    if (values.size() % 2) return *mid;
    const auto lower = *std::max_element(values.begin(), mid);
    return static_cast<T>((lower + *mid) / static_cast<T>(2));
}

double percentile_sorted(const std::vector<double>& sorted, double fraction) {
    if (sorted.empty()) throw std::runtime_error("percentile of empty vector");
    // Match MATLAB's round(fraction*N), converted to zero-based indexing.
    auto one_based = static_cast<long long>(std::llround(fraction * sorted.size()));
    one_based = std::clamp<long long>(one_based, 1, static_cast<long long>(sorted.size()));
    return sorted[static_cast<std::size_t>(one_based - 1)];
}

std::uint32_t bits_to_uint(const std::vector<int>& bits, std::size_t first, std::size_t count) {
    std::uint32_t value = 0;
    for (std::size_t i = 0; i < count; ++i) {
        value = (value << 1U) | static_cast<std::uint32_t>(bits.at(first + i) != 0);
    }
    return value;
}

std::vector<std::uint8_t> bits_to_bytes(const std::vector<int>& bits, std::size_t count) {
    if (count % 8 != 0 || count > bits.size()) throw std::runtime_error("invalid byte bit count");
    std::vector<std::uint8_t> bytes(count / 8);
    for (std::size_t k = 0; k < bytes.size(); ++k) {
        std::uint8_t value = 0;
        for (std::size_t b = 0; b < 8; ++b) {
            value = static_cast<std::uint8_t>((value << 1U) | (bits[k * 8 + b] != 0));
        }
        bytes[k] = value;
    }
    return bytes;
}

std::vector<int> sync_bits(std::uint32_t word) {
    std::vector<int> result;
    result.reserve(32);
    for (int byte = 0; byte < 4; ++byte) {
        const auto value = static_cast<std::uint8_t>((word >> (8 * byte)) & 0xffU);
        for (int bit = 7; bit >= 0; --bit) result.push_back((value >> bit) & 1U);
    }
    return result;
}

double bessel_i0(double x) {
    double sum = 1.0;
    double term = 1.0;
    const double y = x * x / 4.0;
    for (int k = 1; k < 40; ++k) {
        term *= y / (static_cast<double>(k) * k);
        sum += term;
        if (term < sum * 1e-15) break;
    }
    return sum;
}

std::vector<double> decimation_filter(int factor) {
    // Equivalent shape to MATLAB resample's default Kaiser anti-alias filter:
    // length 20*D+1, cutoff at the new Nyquist frequency.
    const int half = 10 * factor;
    const double beta = 5.0;
    const double denom = bessel_i0(beta);
    std::vector<double> taps(static_cast<std::size_t>(2 * half + 1));
    double sum = 0;
    for (int k = -half; k <= half; ++k) {
        const double sinc = k == 0 ? 1.0 : std::sin(kPi * k / factor) / (kPi * k / factor);
        const double ratio = static_cast<double>(k) / half;
        const double window = bessel_i0(beta * std::sqrt(std::max(0.0, 1.0 - ratio * ratio))) / denom;
        const double value = sinc * window;
        taps[static_cast<std::size_t>(k + half)] = value;
        sum += value;
    }
    for (auto& tap : taps) tap /= sum;
    return taps;
}

std::vector<std::complex<double>> decimate(const std::vector<std::complex<double>>& input, int factor) {
    if (factor <= 0) throw std::runtime_error("invalid decimation factor");
    const auto taps = decimation_filter(factor);
    const int half = static_cast<int>((taps.size() - 1) / 2);
    const std::size_t out_count = (input.size() + static_cast<std::size_t>(factor) - 1) /
                                  static_cast<std::size_t>(factor);
    std::vector<std::complex<double>> output(out_count);
    for (std::size_t out = 0; out < out_count; ++out) {
        const auto center = static_cast<long long>(out * static_cast<std::size_t>(factor));
        std::complex<double> acc{};
        const auto first = std::max<long long>(0, center - half);
        const auto last = std::min<long long>(static_cast<long long>(input.size()) - 1, center + half);
        for (auto index = first; index <= last; ++index) {
            const auto tap_index = static_cast<std::size_t>(index - center + half);
            acc += input[static_cast<std::size_t>(index)] * taps[tap_index];
        }
        output[out] = acc;
    }
    return output;
}

struct Demodulated {
    std::vector<std::complex<double>> samples;
    std::vector<double> metric;
    double sample_rate = 0;
    int sps = 0;
};

Demodulated demod_prepare(const std::vector<Sample>& iq, std::size_t i0, std::size_t i1,
                          double frequency_offset, const Config& cfg) {
    if (i0 >= i1 || i1 > iq.size()) throw std::runtime_error("invalid demodulation window");
    const double target_rate = cfg.bit_rate * cfg.demod_sps;
    const double exact_factor = cfg.sample_rate / target_rate;
    const int factor = static_cast<int>(std::llround(exact_factor));
    if (std::abs(exact_factor - factor) > 1e-9) {
        throw std::runtime_error("this C++ port currently requires an integer demodulation decimator");
    }

    std::vector<std::complex<double>> mixed(i1 - i0);
    for (std::size_t n = 0; n < mixed.size(); ++n) {
        const double phase = -2.0 * kPi * frequency_offset * n / cfg.sample_rate;
        mixed[n] = static_cast<std::complex<double>>(iq[i0 + n]) * std::polar(1.0, phase);
    }
    Demodulated out;
    out.samples = decimate(mixed, factor);
    out.sample_rate = cfg.sample_rate / factor;
    out.sps = static_cast<int>(std::llround(out.sample_rate / cfg.bit_rate));
    if (std::abs(out.sample_rate / cfg.bit_rate - out.sps) > 1e-6) {
        throw std::runtime_error("demodulated samples per bit is not integral");
    }
    out.metric.assign(out.samples.size(), std::numeric_limits<double>::quiet_NaN());
    const int quarter = std::max(1, static_cast<int>(std::llround(out.sps / 4.0)));
    for (std::size_t k = static_cast<std::size_t>(quarter);
         k + static_cast<std::size_t>(quarter) < out.samples.size(); ++k) {
        out.metric[k] = std::arg(out.samples[k + quarter] * std::conj(out.samples[k - quarter])) /
                        (2.0 * quarter);
    }
    return out;
}

std::pair<std::size_t, std::size_t> time_window(const std::vector<Sample>& iq, double t0,
                                                 double t1, const Config& cfg) {
    t0 = std::max(0.0, t0);
    t1 = std::min(iq.size() / cfg.sample_rate, t1);
    const auto i0 = std::min(iq.size(), static_cast<std::size_t>(std::floor(t0 * cfg.sample_rate)));
    const auto i1 = std::min(iq.size(), static_cast<std::size_t>(std::ceil(t1 * cfg.sample_rate)));
    return {i0, i1};
}

std::vector<Hop> detect_hops_single_max_baseline(const std::vector<Sample>& iq,
                                                  const Config& cfg) {
    const auto nfft = cfg.detector_nfft;
    if (iq.size() < nfft) throw std::runtime_error("IQ capture is shorter than one detector FFT");
    const std::size_t frames = 1 + (iq.size() - nfft) / cfg.detector_step;
    std::vector<double> peak_frequency(frames), score_db(frames), times(frames);
    std::vector<float> input(2 * nfft), output(2 * nfft);
    auto plan = fftwf_plan_dft_1d(
        static_cast<int>(nfft), reinterpret_cast<fftwf_complex*>(input.data()),
        reinterpret_cast<fftwf_complex*>(output.data()), FFTW_FORWARD, FFTW_ESTIMATE);
    if (!plan) throw std::runtime_error("FFTW plan creation failed");

    std::vector<float> power(nfft);
    for (std::size_t frame = 0; frame < frames; ++frame) {
        const auto start = frame * cfg.detector_step;
        for (std::size_t n = 0; n < nfft; ++n) {
            const float window = static_cast<float>(0.5 - 0.5 * std::cos(2.0 * kPi * n / (nfft - 1)));
            input[2 * n] = iq[start + n].real() * window;
            input[2 * n + 1] = iq[start + n].imag() * window;
        }
        fftwf_execute(plan);
        std::size_t maximum_index = 0;
        float maximum_power = -1;
        for (std::size_t k = 0; k < nfft; ++k) {
            power[k] = output[2 * k] * output[2 * k] +
                       output[2 * k + 1] * output[2 * k + 1];
            if (power[k] > maximum_power) {
                maximum_power = power[k];
                maximum_index = k;
            }
        }
        const float noise = median(power);
        const auto signed_bin = maximum_index < nfft / 2
                                    ? static_cast<long long>(maximum_index)
                                    : static_cast<long long>(maximum_index) - static_cast<long long>(nfft);
        peak_frequency[frame] = signed_bin * cfg.sample_rate / nfft;
        score_db[frame] = 10.0 * std::log10((maximum_power + 1e-30f) / (noise + 1e-30f));
        times[frame] = (start + nfft / 2.0) / cfg.sample_rate;
    }
    fftwf_destroy_plan(plan);

    auto smooth = peak_frequency;
    for (std::size_t k = 1; k + 1 < frames; ++k) {
        smooth[k] = median(std::vector<double>{peak_frequency[k - 1], peak_frequency[k], peak_frequency[k + 1]});
    }
    std::vector<std::size_t> active;
    for (std::size_t k = 0; k < frames; ++k) if (score_db[k] > cfg.detector_score_db) active.push_back(k);
    if (active.empty()) throw std::runtime_error("no LR-FHSS-like signal detected");

    std::vector<std::vector<std::size_t>> segments(1, {active.front()});
    for (std::size_t i = 1; i < active.size(); ++i) {
        const auto k = active[i];
        const auto previous = segments.back().back();
        if (k - previous > 1 || std::abs(smooth[k] - smooth[previous]) > cfg.hop_change_hz) {
            segments.push_back({k});
        } else {
            segments.back().push_back(k);
        }
    }

    std::vector<Hop> hops(segments.size());
    for (std::size_t h = 0; h < segments.size(); ++h) {
        std::vector<double> frequencies, scores;
        for (const auto frame : segments[h]) {
            frequencies.push_back(peak_frequency[frame]);
            scores.push_back(score_db[frame]);
        }
        auto& hop = hops[h];
        hop.number = h + 1;
        hop.frequency_offset_hz = median(frequencies);
        hop.score_db = median(scores);
        const double coarse_duration = segments[h].size() * cfg.detector_step / cfg.sample_rate;
        hop.type = coarse_duration > cfg.header_classify_sec ? HopType::Header : HopType::Payload;
        hop.observed_start_sec = std::max(
            0.0, times[segments[h].front()] - nfft / (2.0 * cfg.sample_rate));
        hop.observed_end_sec = std::min(
            iq.size() / cfg.sample_rate,
            times[segments[h].back()] + nfft / (2.0 * cfg.sample_rate));

        if (h == 0) {
            hop.start_sec = std::max(0.0, times[segments[h].front()] - nfft / (2.0 * cfg.sample_rate));
        } else {
            hop.start_sec = 0.5 * (times[segments[h - 1].back()] + times[segments[h].front()]);
        }
        if (h + 1 == segments.size()) {
            hop.end_sec = std::min(iq.size() / cfg.sample_rate,
                                   times[segments[h].back()] + nfft / (2.0 * cfg.sample_rate));
        } else {
            hop.end_sec = 0.5 * (times[segments[h].back()] + times[segments[h + 1].front()]);
        }
    }
    if (hops.front().type == HopType::Header) {
        hops.front().start_sec = std::max(0.0, hops.front().end_sec - cfg.header_duration());
    }
    if (hops.back().type == HopType::Payload) {
        hops.back().end_sec = std::min(iq.size() / cfg.sample_rate,
                                       hops.back().start_sec + cfg.payload_duration());
    }
    return hops;
}

struct HeaderViterbiResult {
    std::vector<int> bits;
    double cost = kInf;
    int state = 0;
    bool crc_pass = false;
    std::uint8_t crc_received = 0;
    std::uint8_t crc_calculated = 0;
};

std::vector<double> deinterleave_header(const std::vector<double>& physical) {
    static constexpr std::array<int, 80> index = {
         1,23,45,63, 6,28,50,68,11,33,55,73,15,37,59,77,19,41,
         2,24,46,64, 7,29,51,69,12,34,56,74,16,38,60,78,20,42,
         3,25,47,65, 8,30,52,70,13,35,57,75,17,39,61,79,21,43,
         4,26,48,66, 9,31,53,71,14,36,58,76,18,40,62,80,22,44,
         5,27,49,67,10,32,54,72
    };
    if (physical.size() != 80) throw std::runtime_error("header deinterleaver expects 80 values");
    std::vector<double> result(80);
    for (std::size_t i = 0; i < result.size(); ++i) result[i] = physical[index[i] - 1];
    return result;
}

HeaderViterbiResult viterbi_header(const std::vector<double>& coded) {
    if (coded.size() != 80) throw std::runtime_error("header Viterbi expects 80 soft bits");
    double scale = median([&] {
        std::vector<double> values(coded.size());
        std::transform(coded.begin(), coded.end(), values.begin(), [](double v) { return std::abs(v); });
        return values;
    }());
    if (!std::isfinite(scale) || scale < 1e-9) scale = 1;

    static constexpr int outputs[16][2] = {
        {0,3},{1,2},{2,1},{3,0},{2,1},{3,0},{0,3},{1,2},
        {3,0},{2,1},{1,2},{0,3},{1,2},{0,3},{3,0},{2,1}
    };
    HeaderViterbiResult best;
    bool found = false;
    for (int start_state = 0; start_state < 16; ++start_state) {
        std::array<double, 16> cost;
        cost.fill(kInf);
        cost[start_state] = 0;
        std::array<std::array<int, 40>, 16> paths{};
        for (int i = 0; i < 40; ++i) {
            std::array<double, 16> next_cost;
            next_cost.fill(kInf);
            std::array<std::array<int, 40>, 16> next_paths{};
            const double rx0 = std::clamp(coded[2 * i] / scale, -3.0, 3.0);
            const double rx1 = std::clamp(coded[2 * i + 1] / scale, -3.0, 3.0);
            for (int state = 0; state < 16; ++state) {
                if (!std::isfinite(cost[state])) continue;
                for (int input = 0; input <= 1; ++input) {
                    const int next_state = 2 * (state % 8) + input;
                    const int out = outputs[state][input];
                    const double expected0 = ((out >> 1) & 1) ? 1.0 : -1.0;
                    const double expected1 = (out & 1) ? 1.0 : -1.0;
                    const double branch = std::pow(rx0 - expected0, 2) + std::pow(rx1 - expected1, 2);
                    const double candidate = cost[state] + branch;
                    if (candidate < next_cost[next_state]) {
                        next_cost[next_state] = candidate;
                        next_paths[next_state] = paths[state];
                        next_paths[next_state][i] = input;
                    }
                }
            }
            cost = next_cost;
            paths = next_paths;
        }
        std::vector<int> bits(paths[start_state].begin(), paths[start_state].end());
        const auto calculated = crc8(std::vector<int>(bits.begin(), bits.begin() + 32));
        const auto received = static_cast<std::uint8_t>(bits_to_uint(bits, 32, 8));
        const bool passes = calculated == received;
        if (!found || (passes && !best.crc_pass) || (passes == best.crc_pass && cost[start_state] < best.cost)) {
            found = true;
            best.bits = std::move(bits);
            best.cost = cost[start_state];
            best.state = start_state;
            best.crc_pass = passes;
            best.crc_received = received;
            best.crc_calculated = calculated;
        }
    }
    return best;
}

Header parse_header(const std::vector<int>& bits) {
    if (bits.size() != 40) throw std::runtime_error("decoded header must contain 40 bits");
    Header header;
    header.payload_length = static_cast<int>(bits_to_uint(bits, 0, 8));
    header.modulation_code = static_cast<int>(bits_to_uint(bits, 8, 3));
    header.cr_code = static_cast<int>(bits_to_uint(bits, 11, 2));
    header.grid_code = bits[13];
    header.hopping_enabled = bits[14] != 0;
    header.bandwidth_code = static_cast<int>(bits_to_uint(bits, 15, 4));
    header.hop_sequence = static_cast<int>(bits_to_uint(bits, 19, 9));
    header.sync_index = static_cast<int>(bits_to_uint(bits, 28, 2));
    header.future_use = static_cast<int>(bits_to_uint(bits, 30, 2));
    header.crc = static_cast<int>(bits_to_uint(bits, 32, 8));

    static const std::array<std::string, 8> modulation_names =
        {"GMSK", "code 1", "code 2", "code 3", "code 4", "code 5", "code 6", "code 7"};
    static const std::array<std::string, 4> coding_rates = {"5/6", "2/3", "1/2", "1/3"};
    static constexpr std::array<double, 10> bandwidths =
        {39.06, 85.94, 136.72, 183.59, 335.94, 386.72, 722.66, 773.44, 1523.4, 1574.2};
    header.modulation = modulation_names.at(static_cast<std::size_t>(header.modulation_code));
    header.coding_rate = coding_rates.at(static_cast<std::size_t>(header.cr_code));
    header.grid = header.grid_code == 0 ? "25.390625 kHz (FCC grid)" : "3.90625 kHz (non-FCC grid)";
    if (header.bandwidth_code < 0 || header.bandwidth_code >= static_cast<int>(bandwidths.size())) {
        throw std::runtime_error("unsupported LR-FHSS bandwidth code");
    }
    header.bandwidth_khz = bandwidths[static_cast<std::size_t>(header.bandwidth_code)];
    header.header_count = header.sync_index + 1;
    const int base_bits = (header.payload_length + 2) * 8 + 6;
    switch (header.cr_code) {
        case 0: header.payload_coded_bits = (base_bits * 6 + 4) / 5; break;
        case 1: header.payload_coded_bits = (base_bits * 3) / 2; break;
        case 2: header.payload_coded_bits = base_bits * 2; break;
        case 3: header.payload_coded_bits = base_bits * 3; break;
        default: throw std::runtime_error("unsupported coding rate");
    }
    header.expected_payload_hops = (header.payload_coded_bits + 47) / 48;
    header.expected_total_hops = header.header_count + header.expected_payload_hops;
    return header;
}

struct HeaderCandidate {
    bool valid = false;
    int phase = 0;
    int polarity = 1;
    std::size_t sync_start = 0;
    std::size_t header_start = 0;
    int mismatch = 0;
    double correlation = 0;
    double metric_offset = 0;
    HeaderViterbiResult viterbi;
};

bool better_header(const HeaderCandidate& a, const HeaderCandidate& b) {
    if (!b.valid) return true;
    if (a.viterbi.crc_pass != b.viterbi.crc_pass) return a.viterbi.crc_pass;
    if (std::abs(a.viterbi.cost - b.viterbi.cost) > 1e-12) return a.viterbi.cost < b.viterbi.cost;
    if (a.mismatch != b.mismatch) return a.mismatch < b.mismatch;
    return a.correlation > b.correlation;
}

Header decode_header(const std::vector<Sample>& iq, const std::vector<Hop>& hops, const Config& cfg) {
    const auto iterator = std::find_if(hops.begin(), hops.end(), [](const Hop& hop) {
        return hop.type == HopType::Header;
    });
    if (iterator == hops.end()) throw std::runtime_error("no Header-like hop was detected");
    const std::size_t hop_index = static_cast<std::size_t>(iterator - hops.begin());
    const auto [i0, i1] = time_window(iq, iterator->start_sec - cfg.header_pad_sec,
                                      iterator->end_sec + cfg.header_pad_sec, cfg);
    auto demod = demod_prepare(iq, i0, i1, iterator->frequency_offset_hz, cfg);
    const auto target_bits = sync_bits(cfg.sync_word);
    std::vector<double> target_soft(32);
    std::transform(target_bits.begin(), target_bits.end(), target_soft.begin(),
                   [](int bit) { return bit ? 1.0 : -1.0; });

    HeaderCandidate best;
    for (int phase = 0; phase < demod.sps; ++phase) {
        std::vector<double> values;
        for (std::size_t k = static_cast<std::size_t>(phase); k < demod.metric.size(); k += demod.sps) {
            values.push_back(demod.metric[k]);
        }
        std::vector<double> finite;
        std::copy_if(values.begin(), values.end(), std::back_inserter(finite),
                     [](double v) { return std::isfinite(v); });
        if (finite.size() < 80) continue;
        std::sort(finite.begin(), finite.end());
        const double offset = 0.5 * (percentile_sorted(finite, 0.20) + percentile_sorted(finite, 0.80));
        for (const int polarity : {1, -1}) {
            std::vector<double> soft(values.size());
            std::transform(values.begin(), values.end(), soft.begin(),
                           [=](double v) { return polarity * (v - offset); });
            for (std::size_t sync_start = 0; sync_start + 32 <= soft.size(); ++sync_start) {
                double dot = 0, energy = 0;
                int mismatch = 0;
                bool finite_window = true;
                for (std::size_t k = 0; k < 32; ++k) {
                    if (!std::isfinite(soft[sync_start + k])) { finite_window = false; break; }
                    mismatch += (soft[sync_start + k] > 0) != (target_bits[k] != 0);
                    dot += soft[sync_start + k] * target_soft[k];
                    energy += soft[sync_start + k] * soft[sync_start + k];
                }
                if (!finite_window) continue;
                const double correlation = dot / (std::sqrt(energy) * std::sqrt(32.0) + 1e-30);
                if (mismatch > cfg.max_sync_bit_errors || correlation < cfg.min_sync_correlation) continue;
                const long long header_start = static_cast<long long>(sync_start) -
                                               (cfg.sync_physical_start_bit - 1);
                if (header_start < 0 || header_start + cfg.header_bits > static_cast<long long>(soft.size())) continue;
                std::vector<double> physical;
                physical.reserve(80);
                physical.insert(physical.end(), soft.begin() + header_start + 2,
                                soft.begin() + header_start + 42);
                physical.insert(physical.end(), soft.begin() + header_start + 74,
                                soft.begin() + header_start + 114);
                HeaderCandidate candidate;
                candidate.valid = true;
                candidate.phase = phase;
                candidate.polarity = polarity;
                candidate.sync_start = sync_start;
                candidate.header_start = static_cast<std::size_t>(header_start);
                candidate.mismatch = mismatch;
                candidate.correlation = correlation;
                candidate.metric_offset = offset;
                candidate.viterbi = viterbi_header(deinterleave_header(physical));
                if (better_header(candidate, best)) best = std::move(candidate);
            }
        }
    }
    if (!best.valid) throw std::runtime_error("could not find LR-FHSS sync/header");

    auto header = parse_header(best.viterbi.bits);
    header.crc_pass = best.viterbi.crc_pass;
    header.crc_received = best.viterbi.crc_received;
    header.crc_calculated = best.viterbi.crc_calculated;
    header.viterbi_cost = best.viterbi.cost;
    header.tail_biting_state = best.viterbi.state;
    header.sync_mismatch = best.mismatch;
    header.sync_correlation = best.correlation;
    header.bit_timing_phase = best.phase;
    header.samples_per_bit = demod.sps;
    const std::size_t center = static_cast<std::size_t>(best.phase) + best.header_start * demod.sps;
    header.header_start_time = i0 / cfg.sample_rate + center / demod.sample_rate - 0.5 / cfg.bit_rate;
    header.sync_start_time = header.header_start_time +
                             (cfg.sync_physical_start_bit - 1) / cfg.bit_rate;
    header.residual_cfo_hz = best.metric_offset * demod.sample_rate / (2.0 * kPi);
    header.header_hop_index = hop_index;
    header.header_rf_hz = cfg.center_frequency + iterator->frequency_offset_hz;
    header.demod_polarity = best.polarity;
    return header;
}

std::array<int, 3> conv13_output(int state, int input) {
    const auto reg = static_cast<std::uint8_t>(input + (state << 1));
    static constexpr std::array<std::uint8_t, 3> masks = {0x6d, 0x4f, 0x57};
    std::array<int, 3> output{};
    for (std::size_t i = 0; i < masks.size(); ++i) {
        output[i] = std::popcount(static_cast<unsigned>(reg & masks[i])) & 1;
    }
    return output;
}

struct PayloadViterbiResult {
    std::vector<int> bits;
    double cost = kInf;
    bool tail_zero = false;
};

PayloadViterbiResult viterbi_payload(const std::vector<double>& coded,
                                     const std::vector<bool>& known) {
    if (coded.size() != known.size() || coded.size() % 3 != 0) {
        throw std::runtime_error("invalid payload Viterbi input");
    }
    std::vector<double> known_magnitudes;
    for (std::size_t i = 0; i < coded.size(); ++i) if (known[i]) known_magnitudes.push_back(std::abs(coded[i]));
    double scale = median(known_magnitudes);
    if (!std::isfinite(scale) || scale < 1e-12) scale = 1;

    const std::size_t bit_count = coded.size() / 3;
    std::array<double, 64> costs;
    costs.fill(kInf);
    costs[0] = 0;
    std::vector<std::array<std::uint8_t, 64>> previous_state(bit_count);
    std::vector<std::array<std::uint8_t, 64>> previous_bit(bit_count);
    for (std::size_t bit = 0; bit < bit_count; ++bit) {
        std::array<double, 64> next_cost;
        next_cost.fill(kInf);
        for (int state = 0; state < 64; ++state) {
            if (costs[state] >= kInf / 2) continue;
            for (int input = 0; input <= 1; ++input) {
                const int next_state = (2 * state + input) % 64;
                const auto expected = conv13_output(state, input);
                double branch = 0;
                for (int k = 0; k < 3; ++k) {
                    const auto index = bit * 3 + static_cast<std::size_t>(k);
                    if (!known[index]) continue;
                    const double received = std::clamp(coded[index] / scale, -4.0, 4.0);
                    const double target = expected[k] ? 1.0 : -1.0;
                    branch += std::pow(received - target, 2);
                }
                const double candidate = costs[state] + branch;
                if (candidate < next_cost[next_state]) {
                    next_cost[next_state] = candidate;
                    previous_state[bit][next_state] = static_cast<std::uint8_t>(state);
                    previous_bit[bit][next_state] = static_cast<std::uint8_t>(input);
                }
            }
        }
        costs = next_cost;
    }
    if (costs[0] >= kInf / 2) throw std::runtime_error("payload Viterbi could not reach state zero");
    PayloadViterbiResult result;
    result.bits.resize(bit_count);
    int state = 0;
    for (std::size_t bit = bit_count; bit-- > 0;) {
        result.bits[bit] = previous_bit[bit][state];
        state = previous_state[bit][state];
    }
    result.cost = costs[0];
    result.tail_zero = result.bits.size() >= 6 &&
                       std::all_of(result.bits.end() - 6, result.bits.end(), [](int bit) { return bit == 0; });
    return result;
}

double refine_header_start(const std::vector<Sample>& iq, const Hop& hop, const Config& cfg) {
    const auto [i0, i1] = time_window(iq, hop.start_sec - cfg.header_pad_sec,
                                      hop.end_sec + cfg.header_pad_sec, cfg);
    const auto demod = demod_prepare(iq, i0, i1, hop.frequency_offset_hz, cfg);
    const auto target_bits = sync_bits(cfg.sync_word);
    std::vector<double> target_soft(32);
    std::transform(target_bits.begin(), target_bits.end(), target_soft.begin(),
                   [](int bit) { return bit ? 1.0 : -1.0; });
    int best_mismatch = std::numeric_limits<int>::max();
    double best_correlation = -std::numeric_limits<double>::infinity();
    double best_start = std::numeric_limits<double>::quiet_NaN();

    for (int phase = 0; phase < demod.sps; ++phase) {
        std::vector<double> values;
        for (std::size_t k = static_cast<std::size_t>(phase); k < demod.metric.size(); k += demod.sps) {
            values.push_back(demod.metric[k]);
        }
        std::vector<double> finite;
        std::copy_if(values.begin(), values.end(), std::back_inserter(finite),
                     [](double v) { return std::isfinite(v); });
        if (finite.size() < 80) continue;
        std::sort(finite.begin(), finite.end());
        const double offset = 0.5 * (percentile_sorted(finite, 0.20) + percentile_sorted(finite, 0.80));
        for (const int polarity : {1, -1}) {
            std::vector<double> soft(values.size());
            std::transform(values.begin(), values.end(), soft.begin(),
                           [=](double value) { return polarity * (value - offset); });
            for (std::size_t start = 0; start + 32 <= soft.size(); ++start) {
                bool valid = true;
                int mismatch = 0;
                double dot = 0, energy = 0;
                for (std::size_t k = 0; k < 32; ++k) {
                    const double value = soft[start + k];
                    if (!std::isfinite(value)) { valid = false; break; }
                    mismatch += (value > 0) != (target_bits[k] != 0);
                    dot += value * target_soft[k];
                    energy += value * value;
                }
                if (!valid) continue;
                const long long header_start = static_cast<long long>(start) -
                                               (cfg.sync_physical_start_bit - 1);
                if (header_start < 0 || header_start + cfg.header_bits > static_cast<long long>(soft.size())) continue;
                const double correlation = dot / (std::sqrt(energy) * std::sqrt(32.0) + 1e-30);
                if (mismatch < best_mismatch || (mismatch == best_mismatch && correlation > best_correlation)) {
                    best_mismatch = mismatch;
                    best_correlation = correlation;
                    const auto center = static_cast<std::size_t>(phase) +
                                        static_cast<std::size_t>(header_start) * demod.sps;
                    best_start = i0 / cfg.sample_rate + center / demod.sample_rate - 0.5 / cfg.bit_rate;
                }
            }
        }
    }
    if (!std::isfinite(best_start) || best_mismatch > cfg.max_sync_bit_errors) {
        throw std::runtime_error("could not refine final Header timing");
    }
    return best_start;
}

struct PayloadTimingCandidate {
    std::vector<double> soft;
    FragmentInfo info;
    double score = -std::numeric_limits<double>::infinity();
};

std::vector<PayloadTimingCandidate> demod_payload_fragment_candidates(
    const std::vector<Sample>& iq, const Hop& hop, double expected_start,
    const Config& cfg, int polarity) {
    const auto [i0, i1] = time_window(iq, expected_start - cfg.payload_pad_sec,
                                      expected_start + cfg.payload_duration() + cfg.payload_pad_sec, cfg);
    const auto demod = demod_prepare(iq, i0, i1, hop.frequency_offset_hz, cfg);
    const double first_input_time = i0 / cfg.sample_rate;
    const double predicted_center = (expected_start + 0.5 / cfg.bit_rate - first_input_time) *
                                    demod.sample_rate;
    std::vector<PayloadTimingCandidate> candidates;
    for (int delta = -cfg.payload_timing_search_samples; delta <= cfg.payload_timing_search_samples; ++delta) {
        std::vector<double> values(cfg.payload_fragment_bits);
        bool valid = true;
        for (int bit = 0; bit < cfg.payload_fragment_bits; ++bit) {
            const auto center = static_cast<long long>(std::llround(predicted_center + delta + bit * demod.sps));
            if (center < 0 || center >= static_cast<long long>(demod.metric.size()) ||
                !std::isfinite(demod.metric[static_cast<std::size_t>(center)])) {
                valid = false;
                break;
            }
            values[bit] = polarity * demod.metric[static_cast<std::size_t>(center)];
        }
        if (!valid) continue;
        const double med = median(values);
        std::vector<double> low, high;
        for (const auto value : values) (value < med ? low : high).push_back(value);
        if (low.size() < 5 || high.size() < 5) continue;
        const double offset = 0.5 * (median(low) + median(high));
        std::vector<double> soft(values.size());
        std::transform(values.begin(), values.end(), soft.begin(), [=](double value) { return value - offset; });
        std::vector<double> magnitudes;
        for (std::size_t k = 2; k < soft.size(); ++k) magnitudes.push_back(std::abs(soft[k]));
        const double amplitude = median(magnitudes);
        std::vector<double> deviations(magnitudes.size());
        std::transform(magnitudes.begin(), magnitudes.end(), deviations.begin(),
                       [=](double value) { return std::abs(value - amplitude); });
        const double quality = amplitude / (median(deviations) + 1e-6);
        const double guard_penalty = soft[1] > 0 ? 50.0 : 0.0;
        const double score = quality - guard_penalty - 0.01 * std::abs(delta);
        PayloadTimingCandidate candidate;
        candidate.soft = std::move(soft);
        candidate.info.timing_adjust_samples = delta;
        candidate.info.residual_cfo_hz = offset * demod.sample_rate / (2.0 * kPi);
        candidate.info.quality = quality;
        candidate.info.guard1_soft = candidate.soft[0];
        candidate.info.guard2_soft = candidate.soft[1];
        candidate.score = score;
        candidates.push_back(std::move(candidate));
    }
    if (candidates.empty()) throw std::runtime_error("could not recover payload fragment timing");
    std::sort(candidates.begin(), candidates.end(), [](const auto& a, const auto& b) {
        return a.score > b.score;
    });
    const auto keep = static_cast<std::size_t>(std::max(1, cfg.payload_timing_list_size));
    if (candidates.size() > keep) candidates.resize(keep);
    return candidates;
}

Payload decode_payload(const std::vector<Sample>& iq, const std::vector<Hop>& hops,
                       const Header& header, const Config& cfg) {
    if (!header.crc_pass) throw std::runtime_error("payload decoding requires a valid Header CRC");
    std::vector<std::size_t> header_rows, payload_rows;
    for (std::size_t i = 0; i < hops.size(); ++i) {
        (hops[i].type == HopType::Header ? header_rows : payload_rows).push_back(i);
    }
    if (header_rows.size() < static_cast<std::size_t>(header.header_count) ||
        payload_rows.size() < static_cast<std::size_t>(header.expected_payload_hops)) {
        throw std::runtime_error("detected hop count disagrees with decoded Header");
    }
    header_rows.resize(static_cast<std::size_t>(header.header_count));
    payload_rows.resize(static_cast<std::size_t>(header.expected_payload_hops));

    Payload payload;
    payload.last_header_start = refine_header_start(iq, hops[header_rows.back()], cfg);
    payload.first_payload_start = payload.last_header_start + cfg.header_duration();
    payload.base_input_bits = (header.payload_length + 2) * 8 + 6;
    payload.base_encoded_bits = payload.base_input_bits * 3;
    const auto keep = payload_puncture_mask(static_cast<std::size_t>(payload.base_encoded_bits), header.cr_code);
    payload.punctured_bits = static_cast<int>(std::count(keep.begin(), keep.end(), true));
    if (payload.punctured_bits != header.payload_coded_bits) {
        throw std::runtime_error("puncture mask length disagrees with Header");
    }
    int remaining = payload.punctured_bits;
    for (int k = 0; k < header.expected_payload_hops; ++k) {
        payload.fragment_widths.push_back(std::min(48, remaining));
        remaining -= payload.fragment_widths.back();
    }
    if (remaining != 0) throw std::runtime_error("could not distribute payload bits among fragments");

    std::vector<std::vector<PayloadTimingCandidate>> fragment_candidates;
    fragment_candidates.reserve(payload_rows.size());
    for (std::size_t k = 0; k < payload_rows.size(); ++k) {
        const auto& hop = hops[payload_rows[k]];
        const double expected = payload.first_payload_start + k * cfg.payload_duration();
        const int width = payload.fragment_widths[k];
        auto candidates = demod_payload_fragment_candidates(
            iq, hop, expected, cfg, header.demod_polarity);
        for (auto& candidate : candidates) {
            candidate.info.fragment = static_cast<int>(k + 1);
            candidate.info.detected_hop = hop.number;
            candidate.info.expected_start = expected;
            candidate.info.rf_mhz = (cfg.center_frequency + hop.frequency_offset_hz) / 1e6;
            candidate.info.coded_bits = width;
        }
        fragment_candidates.push_back(std::move(candidates));
    }

    const auto decode_selection = [&](const std::vector<std::size_t>& selection) {
        Payload candidate = payload;
        candidate.fragments.clear();
        std::vector<double> physical(static_cast<std::size_t>(candidate.punctured_bits));
        std::size_t write = 0;
        for (std::size_t k = 0; k < fragment_candidates.size(); ++k) {
            const auto& timing = fragment_candidates[k].at(selection[k]);
            const int width = candidate.fragment_widths[k];
            std::copy_n(timing.soft.begin() + 2, width,
                        physical.begin() + static_cast<std::ptrdiff_t>(write));
            write += static_cast<std::size_t>(width);
            candidate.fragments.push_back(timing.info);
        }

        const auto positions = payload_interleaver_positions(physical.size());
        std::vector<double> punctured(physical.size());
        for (std::size_t transmitted = 0; transmitted < physical.size(); ++transmitted) {
            punctured[positions[transmitted]] = physical[transmitted];
        }
        std::vector<double> depunctured(static_cast<std::size_t>(candidate.base_encoded_bits));
        std::size_t read = 0;
        for (std::size_t i = 0; i < keep.size(); ++i) {
            if (keep[i]) depunctured[i] = punctured[read++];
        }
        const auto viterbi = viterbi_payload(depunctured, keep);
        candidate.viterbi_cost = viterbi.cost;
        candidate.tail_zero_pass = viterbi.tail_zero;
        const auto coded_bytes = bits_to_bytes(
            viterbi.bits, static_cast<std::size_t>((header.payload_length + 2) * 8));
        candidate.whitened_bytes.assign(
            coded_bytes.begin(), coded_bytes.begin() + header.payload_length);
        candidate.crc_received = static_cast<std::uint16_t>(
            (coded_bytes[header.payload_length] << 8U) |
            coded_bytes[header.payload_length + 1]);
        candidate.crc_calculated = crc16(candidate.whitened_bytes);
        candidate.crc_pass = candidate.crc_received == candidate.crc_calculated;
        candidate.bytes = dewhiten(candidate.whitened_bytes);
        return candidate;
    };

    std::vector<std::size_t> selection(fragment_candidates.size(), 0);
    auto primary = decode_selection(selection);
    if (primary.crc_pass) return primary;

    int tried = 1;
    std::optional<Payload> recovered;
    for (std::size_t fragment = 0; fragment < fragment_candidates.size(); ++fragment) {
        for (std::size_t alternative = 1;
             alternative < fragment_candidates[fragment].size(); ++alternative) {
            selection[fragment] = alternative;
            auto candidate = decode_selection(selection);
            ++tried;
            // A fallback must satisfy both independent PHY invariants.  CRC-16
            // alone is not enough to select a lower-ranked timing hypothesis.
            if (candidate.crc_pass && candidate.tail_zero_pass &&
                (!recovered || candidate.viterbi_cost < recovered->viterbi_cost)) {
                recovered = std::move(candidate);
            }
        }
        selection[fragment] = 0;
    }
    if (recovered) {
        recovered->crc_aided_timing_recovery = true;
        recovered->timing_candidates_tried = tried;
        recovered->primary_crc_received = primary.crc_received;
        recovered->primary_crc_calculated = primary.crc_calculated;
        recovered->primary_tail_zero_pass = primary.tail_zero_pass;
        for (std::size_t k = 0; k < recovered->fragments.size(); ++k) {
            if (recovered->fragments[k].timing_adjust_samples !=
                primary.fragments[k].timing_adjust_samples) {
                recovered->recovered_fragment = static_cast<int>(k + 1);
                recovered->primary_timing_adjust_samples =
                    primary.fragments[k].timing_adjust_samples;
                recovered->recovered_timing_adjust_samples =
                    recovered->fragments[k].timing_adjust_samples;
                break;
            }
        }
        return *recovered;
    }
    primary.timing_candidates_tried = tried;
    return primary;
}

struct HopTheory {
    std::vector<double> rf_hz;
    int n_grid = 0;
    int polynomial = 0;
    int seed = 0;
    int skip = 0;
    double grid_step_hz = 0;
};

std::pair<int, int> next_hop(int state, int n_grid, int polynomial, int seed) {
    while (true) {
        const int lsb = state & 1;
        state >>= 1;
        if (lsb) state ^= polynomial;
        int hop = seed;
        if (hop != state) hop ^= state;
        if (hop <= n_grid) return {hop, state};
    }
}

HopTheory generate_hops(const Header& header, const Config& cfg, std::size_t count) {
    static constexpr std::array<int, 10> channel_count =
        {80, 176, 280, 376, 688, 792, 1480, 1584, 3120, 3224};
    static constexpr std::array<int, 6> poly1 = {33,45,48,51,54,57};
    static constexpr std::array<int, 4> poly2 = {65,68,71,72};
    static constexpr std::array<int, 2> poly3 = {142,149};
    const int channels_per_grid = header.grid_code == 1 ? 8 : 52;
    const int grid_pll_steps = header.grid_code == 1 ? 4096 : 26624;
    HopTheory theory;
    theory.n_grid = channel_count.at(static_cast<std::size_t>(header.bandwidth_code)) / channels_per_grid;
    int state = 6;
    const int sequence = header.hop_sequence;
    switch (theory.n_grid) {
        case 10: case 22: case 28: case 30: case 35: case 47:
            state = 6; theory.polynomial = poly1.at(static_cast<std::size_t>(sequence >> 6)); theory.seed = sequence & 63; break;
        case 60: case 62:
            state = 56; theory.polynomial = poly1.at(static_cast<std::size_t>(sequence >> 6)); theory.seed = sequence & 63; break;
        case 86: case 99:
            state = 6; theory.polynomial = poly2.at(static_cast<std::size_t>(sequence >> 7)); theory.seed = sequence & 127; break;
        case 185: case 198:
            state = 6; theory.polynomial = poly3.at(static_cast<std::size_t>(sequence >> 8)); theory.seed = sequence & 255; break;
        case 390: case 403:
            state = 6; theory.polynomial = 264; theory.seed = sequence; break;
        default: throw std::runtime_error("unsupported hopping Ngrid");
    }
    constexpr double pll_step = 32e6 / (1U << 25U);
    theory.grid_step_hz = grid_pll_steps * pll_step;
    const double half_channel_hz = 512 * pll_step;
    const double sync_correction_hz = 256 * pll_step;
    const int grid_offset = (1 + theory.n_grid % 2) * (channels_per_grid / 2);
    theory.skip = std::max(0, 4 - header.header_count);
    if (header.hopping_enabled) {
        for (int k = 0; k < theory.skip; ++k) state = next_hop(state, theory.n_grid, theory.polynomial, theory.seed).second;
    }
    theory.rf_hz.reserve(count);
    for (std::size_t k = 0; k < count; ++k) {
        int hop_value;
        if (header.hopping_enabled) {
            const auto next = next_hop(state, theory.n_grid, theory.polynomial, theory.seed);
            hop_value = next.first;
            state = next.second;
        } else {
            hop_value = sequence % theory.n_grid + 1;
        }
        int frequency_table = hop_value - 1;
        if (frequency_table >= theory.n_grid / 2) frequency_table -= theory.n_grid;
        double correction = 0;
        if (header.hopping_enabled && k < static_cast<std::size_t>(header.header_count) &&
            (header.header_count - static_cast<int>(k)) % 2 == 0) {
            correction = sync_correction_hz;
        }
        const double offset = -frequency_table * theory.grid_step_hz - grid_offset * half_channel_hz + correction;
        theory.rf_hz.push_back(cfg.center_frequency + offset);
    }
    return theory;
}

std::optional<std::vector<Hop>> associate_hop_track(
    const std::vector<Hop>& candidates, const Header& header, const Config& cfg) {
    const auto count = static_cast<std::size_t>(header.expected_total_hops);
    if (count == 0 || header.header_hop_index >= candidates.size()) return std::nullopt;
    const auto theory = generate_hops(header, cfg, count);
    const double common_offset = header.header_rf_hz - theory.rf_hz.front();
    const double header_duration = cfg.header_duration();
    const double payload_duration = cfg.payload_duration();

    std::vector<Hop> selected;
    selected.reserve(count);
    std::size_t previous = header.header_hop_index;
    for (std::size_t expected_index = 0; expected_index < count; ++expected_index) {
        const bool is_header = expected_index < static_cast<std::size_t>(header.header_count);
        const double expected_start = is_header
            ? header.header_start_time + expected_index * header_duration
            : header.header_start_time + header.header_count * header_duration +
                  (expected_index - static_cast<std::size_t>(header.header_count)) * payload_duration;
        const double duration = is_header ? header_duration : payload_duration;
        const double expected_center = expected_start + 0.5 * duration;
        const double expected_rf = theory.rf_hz[expected_index] + common_offset;

        std::size_t best = candidates.size();
        double best_cost = std::numeric_limits<double>::infinity();
        const std::size_t first = expected_index == 0 ? header.header_hop_index : previous + 1;
        for (std::size_t candidate_index = first;
             candidate_index < candidates.size(); ++candidate_index) {
            if (expected_index == 0 && candidate_index != header.header_hop_index) break;
            const auto& candidate = candidates[candidate_index];
            if ((candidate.type == HopType::Header) != is_header) continue;
            const double observed_center =
                0.5 * (candidate.observed_start_sec + candidate.observed_end_sec);
            const double time_error = std::abs(observed_center - expected_center);
            const double frequency_error = std::abs(
                cfg.center_frequency + candidate.frequency_offset_hz - expected_rf);
            const double observed_duration =
                candidate.observed_end_sec - candidate.observed_start_sec;
            const double duration_error = std::abs(observed_duration - duration);
            const double maximum_time_error = is_header ? 0.14 : 0.075;
            if (time_error > maximum_time_error || frequency_error > 1500.0) continue;
            const double cost = time_error / 0.020 + frequency_error / 500.0 +
                                duration_error / 0.050;
            if (cost < best_cost) {
                best_cost = cost;
                best = candidate_index;
            }
        }
        if (best == candidates.size()) return std::nullopt;
        auto hop = candidates[best];
        hop.number = expected_index + 1;
        hop.type = is_header ? HopType::Header : HopType::Payload;
        hop.start_sec = expected_start;
        hop.end_sec = expected_start + duration;
        hop.theoretical_rf_hz = theory.rf_hz[expected_index];
        selected.push_back(hop);
        previous = best;
    }
    return selected;
}

HopSequenceCheck verify_hops(const std::vector<Hop>& hops, const Header& header, const Config& cfg) {
    const auto theory = generate_hops(header, cfg, hops.size());
    std::vector<double> raw_error(hops.size());
    std::vector<double> times(hops.size());
    for (std::size_t k = 0; k < hops.size(); ++k) {
        raw_error[k] = cfg.center_frequency + hops[k].frequency_offset_hz - theory.rf_hz[k];
        times[k] = 0.5 * (hops[k].observed_start_sec + hops[k].observed_end_sec);
    }
    HopSequenceCheck check;
    // Hopping frequencies are known from the decoded Header. Fit the two
    // receiver nuisance terms that a LEO pass naturally adds: a common CFO and
    // a linear Doppler slope. Sequence errors remain as per-hop residuals.
    const double mean_time = std::accumulate(times.begin(), times.end(), 0.0) / times.size();
    const double mean_error = std::accumulate(raw_error.begin(), raw_error.end(), 0.0) /
                              raw_error.size();
    double covariance = 0.0;
    double time_energy = 0.0;
    for (std::size_t k = 0; k < hops.size(); ++k) {
        const double centered_time = times[k] - mean_time;
        covariance += centered_time * (raw_error[k] - mean_error);
        time_energy += centered_time * centered_time;
    }
    check.doppler_rate_hz_per_sec = time_energy > 0.0 ? covariance / time_energy : 0.0;
    check.common_offset_hz = mean_error - check.doppler_rate_hz_per_sec * mean_time;
    double squares = 0;
    for (std::size_t k = 0; k < hops.size(); ++k) {
        const double modeled = check.common_offset_hz + check.doppler_rate_hz_per_sec * times[k];
        const double residual = raw_error[k] - modeled;
        squares += residual * residual;
        check.max_abs_residual_hz = std::max(check.max_abs_residual_hz, std::abs(residual));
    }
    check.residual_rmse_hz = std::sqrt(squares / raw_error.size());
    check.pass = check.max_abs_residual_hz <= cfg.hop_sequence_tolerance_hz;
    check.n_grid = theory.n_grid;
    check.polynomial = theory.polynomial;
    check.seed = theory.seed;
    check.initial_skip = theory.skip;
    check.grid_step_hz = theory.grid_step_hz;
    return check;
}

} // namespace

std::vector<Sample> read_cf32_le(const std::string& path, std::size_t maximum_samples) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) throw std::runtime_error("cannot open IQ file: " + path);
    const auto bytes = file.tellg();
    if (bytes < 0 || bytes % static_cast<std::streamoff>(2 * sizeof(float)) != 0) {
        throw std::runtime_error("IQ file is not interleaved float32 I/Q");
    }
    constexpr auto bytes_per_sample = static_cast<std::streamoff>(2 * sizeof(float));
    if (static_cast<std::uintmax_t>(bytes / bytes_per_sample) > maximum_samples) {
        throw std::runtime_error("IQ file exceeds sample limit");
    }
    file.seekg(0);
    std::vector<float> raw(static_cast<std::size_t>(bytes) / sizeof(float));
    file.read(reinterpret_cast<char*>(raw.data()), bytes);
    if (!file) throw std::runtime_error("failed while reading IQ file");
    std::vector<Sample> result(raw.size() / 2);
    for (std::size_t k = 0; k < result.size(); ++k) result[k] = {raw[2 * k], raw[2 * k + 1]};
    return result;
}

std::vector<SpectralCandidate> extract_spectral_candidates(
    const std::vector<Sample>& iq, const Config& cfg,
    std::size_t maximum_peaks_per_frame, double minimum_peak_separation_hz) {
    const auto nfft = cfg.detector_nfft;
    if (nfft < 2 || nfft > kMaximumSpectralCandidateNfft ||
        cfg.detector_step == 0 || cfg.detector_step > nfft ||
        !std::isfinite(cfg.sample_rate) || cfg.sample_rate <= 0 ||
        !std::isfinite(cfg.detector_score_db) || iq.size() < nfft) {
        throw std::runtime_error("invalid spectral candidate extractor configuration");
    }
    if (maximum_peaks_per_frame == 0 ||
        maximum_peaks_per_frame > kMaximumSpectralPeaksPerFrame ||
        !std::isfinite(minimum_peak_separation_hz) || minimum_peak_separation_hz < 0) {
        throw std::runtime_error("invalid spectral candidate limits");
    }
    if (iq.size() > kMaximumSpectralCandidateInputSamples) {
        throw std::runtime_error("spectral candidate input exceeds sample limit");
    }
    if (!std::all_of(iq.begin(), iq.end(), [](const Sample& sample) {
            return std::isfinite(sample.real()) && std::isfinite(sample.imag());
        })) {
        throw std::runtime_error("spectral candidate input contains non-finite IQ");
    }
    const std::size_t frames = 1 + (iq.size() - nfft) / cfg.detector_step;
    if (frames > kMaximumSpectralCandidateFrames) {
        throw std::runtime_error("spectral candidate input exceeds frame limit");
    }
    if (frames > kMaximumSpectralCandidateFftPoints / nfft) {
        throw std::runtime_error("spectral candidate work exceeds limit");
    }

    std::vector<float> input(2 * nfft), output(2 * nfft), power(nfft);
    auto plan = fftwf_plan_dft_1d(
        static_cast<int>(nfft), reinterpret_cast<fftwf_complex*>(input.data()),
        reinterpret_cast<fftwf_complex*>(output.data()), FFTW_FORWARD, FFTW_ESTIMATE);
    if (!plan) throw std::runtime_error("FFTW plan creation failed");
    struct PlanGuard {
        fftwf_plan value;
        ~PlanGuard() { fftwf_destroy_plan(value); }
    } plan_guard{plan};

    std::vector<std::size_t> indices(nfft);
    std::iota(indices.begin(), indices.end(), 0);
    std::vector<SpectralCandidate> candidates;
    candidates.reserve(std::min(
        kMaximumSpectralCandidates, frames * maximum_peaks_per_frame));
    const auto candidate_count = std::min(
        nfft, std::max<std::size_t>(128, maximum_peaks_per_frame * 32));

    for (std::size_t frame = 0; frame < frames; ++frame) {
        const auto start = frame * cfg.detector_step;
        for (std::size_t sample = 0; sample < nfft; ++sample) {
            const float window = static_cast<float>(
                0.5 - 0.5 * std::cos(2.0 * kPi * sample / (nfft - 1)));
            input[2 * sample] = iq[start + sample].real() * window;
            input[2 * sample + 1] = iq[start + sample].imag() * window;
        }
        fftwf_execute(plan);
        for (std::size_t bin = 0; bin < nfft; ++bin) {
            power[bin] = output[2 * bin] * output[2 * bin] +
                         output[2 * bin + 1] * output[2 * bin + 1];
            if (!std::isfinite(power[bin])) {
                throw std::runtime_error("spectral candidate FFT produced non-finite power");
            }
        }
        const float noise = median(power);
        std::partial_sort(
            indices.begin(), indices.begin() + static_cast<std::ptrdiff_t>(candidate_count),
            indices.end(), [&power](std::size_t first, std::size_t second) {
                return power[first] > power[second];
            });

        std::vector<double> selected_frequencies;
        selected_frequencies.reserve(maximum_peaks_per_frame);
        for (std::size_t rank = 0; rank < candidate_count; ++rank) {
            const auto bin = indices[rank];
            const double score = 10.0 * std::log10(
                (static_cast<double>(power[bin]) + 1e-30) /
                (static_cast<double>(noise) + 1e-30));
            if (score <= cfg.detector_score_db) break;
            const auto signed_bin = bin < nfft / 2
                                        ? static_cast<long long>(bin)
                                        : static_cast<long long>(bin) -
                                              static_cast<long long>(nfft);
            const double frequency = signed_bin * cfg.sample_rate / nfft;
            const bool separated = std::all_of(
                selected_frequencies.begin(), selected_frequencies.end(),
                [&](double previous) {
                    double distance = std::abs(frequency - previous);
                    distance = std::min(distance, cfg.sample_rate - distance);
                    return distance >= minimum_peak_separation_hz;
                });
            if (!separated) continue;
            if (candidates.size() >= kMaximumSpectralCandidates) {
                throw std::runtime_error("spectral candidate count exceeds limit");
            }

            candidates.push_back({
                .frame_index = frame,
                .frame_start_sample = start,
                .frame_end_sample = start + nfft,
                .time_sec = (start + nfft / 2.0) / cfg.sample_rate,
                .duration_sec = nfft / cfg.sample_rate,
                .frequency_offset_hz = frequency,
                .score_db = score,
                .power = power[bin],
                .noise_power = noise,
            });
            selected_frequencies.push_back(frequency);
            if (selected_frequencies.size() >= maximum_peaks_per_frame) break;
        }
    }
    return candidates;
}

void write_cf32_le(const std::string& path, const std::vector<Sample>& samples) {
    std::ofstream file(path, std::ios::binary);
    if (!file) throw std::runtime_error("cannot create IQ file: " + path);
    for (const auto sample : samples) {
        const std::array<float, 2> pair = {sample.real(), sample.imag()};
        file.write(reinterpret_cast<const char*>(pair.data()), sizeof(pair));
    }
    if (!file) throw std::runtime_error("failed while writing IQ file");
}

std::uint8_t crc8(const std::vector<int>& bits) {
    if (bits.size() != 32) throw std::runtime_error("header CRC-8 expects 32 data bits");
    std::uint8_t crc = 0xff;
    for (std::size_t byte = 0; byte < 4; ++byte) {
        crc ^= static_cast<std::uint8_t>(bits_to_uint(bits, byte * 8, 8));
        for (int k = 0; k < 8; ++k) {
            crc = (crc & 0x80U) ? static_cast<std::uint8_t>((crc << 1U) ^ 0x2fU)
                                : static_cast<std::uint8_t>(crc << 1U);
        }
    }
    return crc;
}

std::uint16_t crc16(const std::vector<std::uint8_t>& data) {
    std::uint16_t crc = 0xffff;
    for (const auto byte : data) {
        crc ^= static_cast<std::uint16_t>(byte << 8U);
        for (int k = 0; k < 8; ++k) {
            crc = (crc & 0x8000U) ? static_cast<std::uint16_t>((crc << 1U) ^ 0x755bU)
                                  : static_cast<std::uint16_t>(crc << 1U);
        }
    }
    return crc;
}

std::vector<std::uint8_t> dewhiten(const std::vector<std::uint8_t>& whitened) {
    std::vector<std::uint8_t> result(whitened.size());
    std::uint8_t lfsr = 0xff;
    for (std::size_t k = 0; k < whitened.size(); ++k) {
        const auto value = static_cast<std::uint8_t>((whitened[k] << 4U) | (whitened[k] >> 4U));
        result[k] = value ^ lfsr;
        const auto new_bit = static_cast<std::uint8_t>(((lfsr >> 7U) ^ (lfsr >> 5U) ^
                                                        (lfsr >> 4U) ^ (lfsr >> 3U)) & 1U);
        lfsr = static_cast<std::uint8_t>((lfsr << 1U) | new_bit);
    }
    return result;
}

std::vector<std::size_t> payload_interleaver_positions(std::size_t n_bits) {
    std::size_t root = 0;
    while (root * root < n_bits) ++root;
    const std::size_t vertical = root / 2;
    const std::size_t step = 2 * root;
    std::vector<std::size_t> result(n_bits);
    std::size_t position = 0, start_index = 0, initial_start = 0, output = 0, left = n_bits;
    while (left > 0) {
        const auto width = std::min<std::size_t>(left, 48);
        for (std::size_t j = 0; j < width; ++j) {
            result[output++] = position;
            position += step;
            if (position >= n_bits) {
                start_index += vertical;
                if (start_index >= step) {
                    ++initial_start;
                    start_index = initial_start;
                }
                position = start_index;
            }
        }
        left -= width;
    }
    auto sorted = result;
    std::sort(sorted.begin(), sorted.end());
    for (std::size_t k = 0; k < sorted.size(); ++k) {
        if (sorted[k] != k) throw std::runtime_error("payload interleaver is not a permutation");
    }
    return result;
}

std::vector<bool> payload_puncture_mask(std::size_t count, int cr_code) {
    if (cr_code == 3) return std::vector<bool>(count, true);
    static constexpr std::array<int, 15> base = {1,1,0,0,1,0,1,0,0,0,1,0,1,0,0};
    int length = 0;
    switch (cr_code) {
        case 0: length = 15; break;
        case 1: length = 6; break;
        case 2: length = 3; break;
        default: throw std::runtime_error("unsupported LR-FHSS coding rate");
    }
    std::vector<bool> result(count);
    for (std::size_t k = 0; k < count; ++k) result[k] = base[k % static_cast<std::size_t>(length)] != 0;
    return result;
}

std::string hex_bytes(const std::vector<std::uint8_t>& bytes) {
    std::ostringstream stream;
    stream << std::uppercase << std::hex << std::setfill('0');
    for (std::size_t k = 0; k < bytes.size(); ++k) {
        if (k) stream << ' ';
        stream << std::setw(2) << static_cast<unsigned>(bytes[k]);
    }
    return stream.str();
}

DecodeResult decode(const std::vector<Sample>& iq, const Config& cfg) {
    const auto detected = detect_hops_single_max_baseline(iq, cfg);

    // A continuous window may contain the tail of one packet, one complete
    // packet and the head of the next. Feeding every detected hop to one
    // decoder can produce a valid payload while making hop-sequence metrics
    // span packet boundaries. Split on real RF-silent gaps and try each burst
    // independently. A normal in-packet carrier transition has essentially no
    // blank time; autonomous firmware deliberately leaves a 500 ms gap.
    std::vector<std::vector<Hop>> bursts(1);
    bursts.back().push_back(detected.front());
    for (std::size_t index = 1; index < detected.size(); ++index) {
        const double blank = detected[index].observed_start_sec -
                             detected[index - 1].observed_end_sec;
        if (blank > cfg.packet_gap_sec) bursts.emplace_back();
        bursts.back().push_back(detected[index]);
    }

    std::string last_error = "no complete LR-FHSS packet in window";
    std::optional<DecodeResult> crc_failure;
    for (const auto& burst : bursts) {
        if (burst.size() < 3) continue;
        try {
            DecodeResult result;
            result.hops = burst;
            result.header = decode_header(iq, result.hops, cfg);
            if (!result.header.crc_pass) {
                last_error = "Header CRC-8 failed";
                continue;
            }
            if (static_cast<int>(result.hops.size()) < result.header.expected_total_hops) {
                last_error = "packet burst is truncated";
                continue;
            }
            if (const auto track = associate_hop_track(result.hops, result.header, cfg)) {
                result.hops = *track;
                result.header.header_hop_index = 0;
            }
            result.payload = decode_payload(iq, result.hops, result.header, cfg);
            result.hop_sequence = verify_hops(result.hops, result.header, cfg);
            if (result.payload.crc_pass && result.hop_sequence.pass) return result;
            if (!crc_failure) crc_failure = result;
        } catch (const std::exception& error) {
            last_error = error.what();
        }
    }
    if (crc_failure) return *crc_failure;
    throw std::runtime_error(last_error);
}

} // namespace lrfhss
