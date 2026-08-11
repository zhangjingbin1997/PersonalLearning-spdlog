/*
 * This content is released under the MIT License as specified in
 * https://raw.githubusercontent.com/gabime/spdlog/master/LICENSE
 */
#include "includes.h"

#ifndef _WIN32
#include "spdlog/sinks/udp_sink.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

namespace {

// Minimal RAII udp receiver bound to an ephemeral port on the loopback device.
class udp_receiver {
public:
    udp_receiver() {
        socket_ = ::socket(AF_INET, SOCK_DGRAM, 0);
        REQUIRE(socket_ >= 0);

        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = ::inet_addr("127.0.0.1");
        addr.sin_port = 0;  // let the kernel pick a free port
        REQUIRE(::bind(socket_, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) == 0);

        sockaddr_in bound{};
        socklen_t bound_len = sizeof(bound);
        REQUIRE(::getsockname(socket_, reinterpret_cast<sockaddr *>(&bound), &bound_len) == 0);
        port_ = ntohs(bound.sin_port);

        timeval timeout{};
        timeout.tv_sec = 3;
        ::setsockopt(socket_, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    }

    udp_receiver(const udp_receiver &) = delete;
    udp_receiver &operator=(const udp_receiver &) = delete;

    ~udp_receiver() {
        if (socket_ >= 0) {
            ::close(socket_);
        }
    }

    uint16_t port() const { return port_; }

    // returns the received datagram, or an empty string on timeout
    std::string receive() {
        char buf[1024];
        auto received = ::recv(socket_, buf, sizeof(buf), 0);
        if (received <= 0) {
            return {};
        }
        return std::string(buf, static_cast<size_t>(received));
    }

private:
    int socket_ = -1;
    uint16_t port_ = 0;
};

}  // namespace

TEST_CASE("udp_sink sends the formatted message", "[udp_sink]") {
    udp_receiver receiver;
    spdlog::sinks::udp_sink_st sink({"127.0.0.1", receiver.port()});
    sink.set_pattern("%v");

    sink.log(spdlog::details::log_msg{"test", spdlog::level::info, "hello udp"});

    REQUIRE(receiver.receive() ==
            spdlog::fmt_lib::format("hello udp{}", spdlog::details::os::default_eol));
}

TEST_CASE("udp_sink sends every message and flush is a no-op", "[udp_sink]") {
    udp_receiver receiver;
    spdlog::sinks::udp_sink_st sink({"127.0.0.1", receiver.port()});
    sink.set_pattern("%v");

    sink.log(spdlog::details::log_msg{"test", spdlog::level::info, "msg1"});
    sink.log(spdlog::details::log_msg{"test", spdlog::level::warn, "msg2"});
    sink.flush();

    using spdlog::details::os::default_eol;
    REQUIRE(receiver.receive() == spdlog::fmt_lib::format("msg1{}", default_eol));
    REQUIRE(receiver.receive() == spdlog::fmt_lib::format("msg2{}", default_eol));
}

TEST_CASE("udp_logger_mt factory", "[udp_sink]") {
    udp_receiver receiver;
    auto logger = spdlog::udp_logger_mt("udp-logger", {"127.0.0.1", receiver.port()});
    logger->set_pattern("%v");

    logger->info("from the factory");

    REQUIRE(receiver.receive() ==
            spdlog::fmt_lib::format("from the factory{}", spdlog::details::os::default_eol));
    spdlog::drop_all();
}

#ifndef SPDLOG_NO_EXCEPTIONS
TEST_CASE("udp_sink invalid address throws", "[udp_sink]") {
    REQUIRE_THROWS_AS(spdlog::sinks::udp_sink_st({"not-an-ip-address", 12345}), spdlog::spdlog_ex);
}
#endif

#endif  // !_WIN32
