#pragma once

#include "lrfhss/decoder.hpp"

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

} // namespace lrfhss
