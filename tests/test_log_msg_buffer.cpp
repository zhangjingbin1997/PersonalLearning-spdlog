/*
 * This content is released under the MIT License as specified in
 * https://raw.githubusercontent.com/gabime/spdlog/master/LICENSE
 */
#include "includes.h"
#include "spdlog/details/log_msg_buffer.h"

using spdlog::details::log_msg;
using spdlog::details::log_msg_buffer;

static log_msg_buffer make_buffered(const char *logger_name,
                                    const char *payload,
                                    spdlog::source_loc loc = {}) {
    // the strings below live on the stack/heap of this function only, so the
    // returned buffer must own copies of them
    std::string owned_name{logger_name};
    std::string owned_payload{payload};
    return log_msg_buffer{log_msg{loc, owned_name, spdlog::level::info, owned_payload}};
}

TEST_CASE("log_msg_buffer owns logger name and payload", "[log_msg_buffer]") {
    auto buffered = make_buffered("logger-name", "the payload");

    REQUIRE(std::string(buffered.logger_name.data(), buffered.logger_name.size()) == "logger-name");
    REQUIRE(std::string(buffered.payload.data(), buffered.payload.size()) == "the payload");
    REQUIRE(buffered.level == spdlog::level::info);
}

TEST_CASE("log_msg_buffer owns the source location strings", "[log_msg_buffer]") {
    log_msg_buffer buffered;
    {
        std::string filename{"some_file.cpp"};
        std::string funcname{"some_function"};
        spdlog::source_loc loc{filename.c_str(), 123, funcname.c_str()};
        buffered = make_buffered("logger", "payload", loc);
    }

    REQUIRE(std::string(buffered.source.filename) == "some_file.cpp");
    REQUIRE(std::string(buffered.source.funcname) == "some_function");
    REQUIRE(buffered.source.line == 123);
    // the strings must have been copied into the buffer, not aliased
    REQUIRE(std::string(buffered.payload.data(), buffered.payload.size()) == "payload");
}

TEST_CASE("log_msg_buffer empty source location stays empty", "[log_msg_buffer]") {
    auto buffered = make_buffered("logger", "payload");

    REQUIRE(buffered.source.empty());
    REQUIRE(buffered.source.filename == nullptr);
    REQUIRE(buffered.source.funcname == nullptr);
}

TEST_CASE("log_msg_buffer copy construct", "[log_msg_buffer]") {
    spdlog::source_loc loc{"file.cpp", 7, "func"};
    auto original = make_buffered("logger", "payload", loc);
    log_msg_buffer copy{original};

    REQUIRE(std::string(copy.logger_name.data(), copy.logger_name.size()) == "logger");
    REQUIRE(std::string(copy.payload.data(), copy.payload.size()) == "payload");
    REQUIRE(std::string(copy.source.filename) == "file.cpp");
    REQUIRE(std::string(copy.source.funcname) == "func");
    // the copy must point into its own buffer
    REQUIRE(copy.payload.data() != original.payload.data());
    REQUIRE(copy.source.filename != original.source.filename);
}

TEST_CASE("log_msg_buffer move construct", "[log_msg_buffer]") {
    spdlog::source_loc loc{"file.cpp", 7, "func"};
    auto original = make_buffered("logger", "payload", loc);
    log_msg_buffer moved{std::move(original)};

    REQUIRE(std::string(moved.logger_name.data(), moved.logger_name.size()) == "logger");
    REQUIRE(std::string(moved.payload.data(), moved.payload.size()) == "payload");
    REQUIRE(std::string(moved.source.filename) == "file.cpp");
    REQUIRE(std::string(moved.source.funcname) == "func");
}

TEST_CASE("log_msg_buffer copy assign", "[log_msg_buffer]") {
    spdlog::source_loc loc{"file.cpp", 7, "func"};
    auto original = make_buffered("logger", "payload", loc);
    auto assigned = make_buffered("other-logger", "other-payload");

    assigned = original;

    REQUIRE(std::string(assigned.logger_name.data(), assigned.logger_name.size()) == "logger");
    REQUIRE(std::string(assigned.payload.data(), assigned.payload.size()) == "payload");
    REQUIRE(std::string(assigned.source.filename) == "file.cpp");
    REQUIRE(std::string(assigned.source.funcname) == "func");
    REQUIRE(assigned.payload.data() != original.payload.data());
}

TEST_CASE("log_msg_buffer move assign", "[log_msg_buffer]") {
    spdlog::source_loc loc{"file.cpp", 7, "func"};
    auto original = make_buffered("logger", "payload", loc);
    auto assigned = make_buffered("other-logger", "other-payload");

    assigned = std::move(original);

    REQUIRE(std::string(assigned.logger_name.data(), assigned.logger_name.size()) == "logger");
    REQUIRE(std::string(assigned.payload.data(), assigned.payload.size()) == "payload");
    REQUIRE(std::string(assigned.source.filename) == "file.cpp");
    REQUIRE(std::string(assigned.source.funcname) == "func");
}

TEST_CASE("log_msg_buffer handles empty payload", "[log_msg_buffer]") {
    auto buffered = make_buffered("", "");
    log_msg_buffer copy{buffered};

    REQUIRE(copy.logger_name.size() == 0);
    REQUIRE(copy.payload.size() == 0);
}
