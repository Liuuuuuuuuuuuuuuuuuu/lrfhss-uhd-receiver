#include "lrfhss/decoder.hpp"
#ifdef LRFHSS_HAVE_UHD
#include "lrfhss/uhd_source.hpp"
#endif

#include <cstdlib>
#include <exception>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>

namespace {

struct Options {
    std::string file;
    std::string save;
    bool uhd = false;
    std::string device = "type=b200";
    std::string antenna = "RX2";
    std::string images = "uhd_images";
    double rate = 2.5e6;
    double frequency = 923.2e6;
    double gain = 30;
    double duration = 2.0;
    int repeat = 1;
    std::size_t channel = 0;
};

void usage(const char* executable) {
    std::cout
        << "LR-FHSS C++/UHD receiver\n\n"
        << "Offline: " << executable << " --file capture.cf32 [--freq 923.2e6] [--rate 2.5e6]\n"
        << "B210:    " << executable << " --uhd [--device type=b200] [--channel 0] [--antenna RX2]\n"
        << "          [--images uhd_images]\n"
        << "          [--freq 923.2e6] [--rate 2.5e6] [--gain 30] [--duration 2] [--repeat 0]\n\n"
        << "--repeat 0 keeps taking and decoding windows until Ctrl-C. --save writes the latest UHD window.\n";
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
        else if (arg == "--uhd") options.uhd = true;
        else if (arg == "--device") options.device = value(i);
        else if (arg == "--antenna") options.antenna = value(i);
        else if (arg == "--images") options.images = value(i);
        else if (arg == "--rate") options.rate = std::stod(value(i));
        else if (arg == "--freq") options.frequency = std::stod(value(i));
        else if (arg == "--gain") options.gain = std::stod(value(i));
        else if (arg == "--channel") options.channel = static_cast<std::size_t>(std::stoul(value(i)));
        else if (arg == "--duration") options.duration = std::stod(value(i));
        else if (arg == "--repeat") options.repeat = std::stoi(value(i));
        else if (arg == "--help" || arg == "-h") { usage(argv[0]); std::exit(0); }
        else throw std::runtime_error("unknown option: " + arg);
    }
    if (options.file.empty() == !options.uhd) {
        throw std::runtime_error("select exactly one input: --file or --uhd");
    }
    return options;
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
              << "Hop sequence       : " << (result.hop_sequence.pass ? "PASS" : "FAIL")
              << " (max residual " << std::fixed << std::setprecision(1)
              << result.hop_sequence.max_abs_residual_hz << " Hz)\n"
              << "Whitened payload   : " << lrfhss::hex_bytes(payload.whitened_bytes) << '\n'
              << "Decoded payload    : " << lrfhss::hex_bytes(payload.bytes) << "\n\n";
}

} // namespace

int main(int argc, char** argv) {
    try {
        const auto options = parse(argc, argv);
        lrfhss::Config config;
        config.sample_rate = options.rate;
        config.center_frequency = options.frequency;
        int iteration = 0;
        do {
            ++iteration;
            std::vector<lrfhss::Sample> samples;
            if (!options.file.empty()) {
                samples = lrfhss::read_cf32_le(options.file);
            } else {
#ifdef LRFHSS_HAVE_UHD
                if (!options.images.empty() && std::filesystem::is_directory(options.images)) {
                    const auto absolute = std::filesystem::absolute(options.images).string();
                    ::setenv("UHD_IMAGES_DIR", absolute.c_str(), 0);
                }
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
            try {
                print_result(lrfhss::decode(samples, config));
            } catch (const std::exception& error) {
                std::cerr << "window " << iteration << " did not decode: " << error.what() << '\n';
                if (!options.uhd || options.repeat == 1) throw;
            }
            if (!options.uhd) break;
        } while (options.repeat == 0 || iteration < options.repeat);
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "error: " << error.what() << '\n';
        return 1;
    }
}
