#include "lrfhss/uhd_source.hpp"

#include <uhd/stream.hpp>
#include <uhd/types/tune_request.hpp>
#include <uhd/usrp/multi_usrp.hpp>

#include <algorithm>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace lrfhss {

class UhdRxStream::Impl {
 public:
    explicit Impl(const UhdCaptureConfig& cfg) {
        usrp = uhd::usrp::multi_usrp::make(cfg.device_args);
        if (!cfg.subdevice.empty()) usrp->set_rx_subdev_spec(cfg.subdevice);
        usrp->set_rx_rate(cfg.sample_rate, cfg.channel);
        usrp->set_rx_freq(uhd::tune_request_t(cfg.center_frequency), cfg.channel);
        usrp->set_rx_gain(cfg.gain_db, cfg.channel);
        usrp->set_rx_antenna(cfg.antenna, cfg.channel);
        std::this_thread::sleep_for(std::chrono::duration<double>(cfg.setup_time_sec));

        rate = usrp->get_rx_rate(cfg.channel);
        std::cerr << "UHD locked settings: rate=" << rate
                  << " Hz, frequency=" << usrp->get_rx_freq(cfg.channel)
                  << " Hz, gain=" << usrp->get_rx_gain(cfg.channel) << " dB\n";

        uhd::stream_args_t args("fc32", "sc16");
        args.channels = {cfg.channel};
        rx = usrp->get_rx_stream(args);
    }

    void stop() {
        if (!running) return;
        uhd::stream_cmd_t command(uhd::stream_cmd_t::STREAM_MODE_STOP_CONTINUOUS);
        rx->issue_stream_cmd(command);
        running = false;
    }

    uhd::usrp::multi_usrp::sptr usrp;
    uhd::rx_streamer::sptr rx;
    double rate = 0.0;
    bool running = false;
    UhdStreamStats stats;
};

UhdRxStream::UhdRxStream(const UhdCaptureConfig& cfg)
    : impl_(std::make_unique<Impl>(cfg)) {}

UhdRxStream::~UhdRxStream() {
    if (impl_) impl_->stop();
}

std::size_t UhdRxStream::max_samples() const { return impl_->rx->get_max_num_samps(); }
double UhdRxStream::actual_rate() const { return impl_->rate; }

std::size_t UhdRxStream::receive(Sample* destination, std::size_t capacity,
                                 double timeout_sec) {
    if (!impl_->running) {
        uhd::stream_cmd_t command(uhd::stream_cmd_t::STREAM_MODE_START_CONTINUOUS);
        command.stream_now = true;
        impl_->rx->issue_stream_cmd(command);
        impl_->running = true;
    }
    uhd::rx_metadata_t md;
    const auto count = impl_->rx->recv(destination, capacity, md, timeout_sec, false);
    if (md.error_code == uhd::rx_metadata_t::ERROR_CODE_TIMEOUT) {
        ++impl_->stats.timeout_events;
        return 0;
    }
    if (md.error_code == uhd::rx_metadata_t::ERROR_CODE_OVERFLOW) {
        ++impl_->stats.overflow_events;
        std::cerr << "warning: UHD overflow in continuous stream\n";
    } else if (md.error_code != uhd::rx_metadata_t::ERROR_CODE_NONE) {
        throw std::runtime_error("UHD receive error: " + md.strerror());
    }
    impl_->stats.received_samples += count;
    return count;
}

void UhdRxStream::stop() { impl_->stop(); }
UhdStreamStats UhdRxStream::stats() const { return impl_->stats; }

std::vector<Sample> capture_uhd(const UhdCaptureConfig& cfg) {
    auto usrp = uhd::usrp::multi_usrp::make(cfg.device_args);
    if (!cfg.subdevice.empty()) {
        usrp->set_rx_subdev_spec(cfg.subdevice);
    }
    usrp->set_rx_rate(cfg.sample_rate, cfg.channel);
    usrp->set_rx_freq(uhd::tune_request_t(cfg.center_frequency), cfg.channel);
    usrp->set_rx_gain(cfg.gain_db, cfg.channel);
    usrp->set_rx_antenna(cfg.antenna, cfg.channel);

    std::this_thread::sleep_for(std::chrono::duration<double>(cfg.setup_time_sec));
    const auto actual_rate = usrp->get_rx_rate(cfg.channel);
    const auto actual_freq = usrp->get_rx_freq(cfg.channel);
    std::cerr << "UHD locked settings: rate=" << actual_rate
              << " Hz, frequency=" << actual_freq
              << " Hz, gain=" << usrp->get_rx_gain(cfg.channel) << " dB\n";

    uhd::stream_args_t stream_args("fc32", "sc16");
    stream_args.channels = {cfg.channel};
    auto rx = usrp->get_rx_stream(stream_args);
    const std::size_t wanted = static_cast<std::size_t>(actual_rate * cfg.duration_sec);
    std::vector<Sample> result(wanted);
    std::vector<Sample> buffer(rx->get_max_num_samps());

    uhd::stream_cmd_t command(uhd::stream_cmd_t::STREAM_MODE_NUM_SAMPS_AND_DONE);
    command.num_samps = wanted;
    command.stream_now = true;
    rx->issue_stream_cmd(command);

    std::size_t received = 0;
    while (received < wanted) {
        uhd::rx_metadata_t md;
        const auto ask = std::min(buffer.size(), wanted - received);
        const auto count = rx->recv(buffer.data(), ask, md, 1.0, false);
        if (md.error_code == uhd::rx_metadata_t::ERROR_CODE_TIMEOUT) {
            throw std::runtime_error("UHD receive timeout");
        }
        if (md.error_code != uhd::rx_metadata_t::ERROR_CODE_NONE &&
            md.error_code != uhd::rx_metadata_t::ERROR_CODE_OVERFLOW) {
            throw std::runtime_error("UHD receive error: " + md.strerror());
        }
        if (md.error_code == uhd::rx_metadata_t::ERROR_CODE_OVERFLOW) {
            std::cerr << "warning: UHD overflow; captured window may be incomplete\n";
        }
        std::copy_n(buffer.begin(), count, result.begin() + static_cast<std::ptrdiff_t>(received));
        received += count;
    }
    result.resize(received);
    return result;
}

} // namespace lrfhss
