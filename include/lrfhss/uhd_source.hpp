#pragma once

#include "lrfhss/decoder.hpp"

#include <cstdint>
#include <memory>
#include <string>

namespace lrfhss {

struct UhdCaptureConfig {
    std::string device_args = "type=b200";
    std::string antenna = "RX2";
    std::string subdevice;
    double sample_rate = 2.5e6;
    double center_frequency = 923.2e6;
    double gain_db = 30.0;
    double duration_sec = 2.0;
    double setup_time_sec = 0.10;
    std::size_t channel = 0;
};

std::vector<Sample> capture_uhd(const UhdCaptureConfig& cfg);

struct UhdStreamStats {
    std::uint64_t received_samples = 0;
    std::uint64_t overflow_events = 0;
    std::uint64_t timeout_events = 0;
};

class UhdRxStream {
 public:
    explicit UhdRxStream(const UhdCaptureConfig& cfg);
    ~UhdRxStream();
    UhdRxStream(const UhdRxStream&) = delete;
    UhdRxStream& operator=(const UhdRxStream&) = delete;

    std::size_t max_samples() const;
    double actual_rate() const;
    std::size_t receive(Sample* destination, std::size_t capacity,
                        double timeout_sec = 1.0);
    void stop();
    UhdStreamStats stats() const;

 private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace lrfhss
