/*
 * This content is released under the MIT License as specified in
 * https://raw.githubusercontent.com/gabime/spdlog/master/LICENSE
 */
#include "includes.h"
#include "test_sink.h"
#include "spdlog/sinks/dist_sink.h"
#include "spdlog/sinks/null_sink.h"

using spdlog::sinks::dist_sink_st;
using spdlog::sinks::test_sink_st;

static spdlog::details::log_msg make_msg(spdlog::level::level_enum lvl, const char *payload) {
    return spdlog::details::log_msg{"test", lvl, payload};
}

TEST_CASE("dist_sink logs to all sub sinks", "[dist_sink]") {
    auto sink1 = std::make_shared<test_sink_st>();
    auto sink2 = std::make_shared<test_sink_st>();
    dist_sink_st dist({sink1, sink2});

    dist.log(make_msg(spdlog::level::info, "msg"));

    REQUIRE(sink1->msg_counter() == 1);
    REQUIRE(sink2->msg_counter() == 1);
}

TEST_CASE("dist_sink add and remove sinks", "[dist_sink]") {
    auto sink1 = std::make_shared<test_sink_st>();
    auto sink2 = std::make_shared<test_sink_st>();
    dist_sink_st dist;

    dist.add_sink(sink1);
    dist.add_sink(sink2);
    REQUIRE(dist.sinks().size() == 2);
    dist.log(make_msg(spdlog::level::info, "msg1"));

    dist.remove_sink(sink1);
    REQUIRE(dist.sinks().size() == 1);
    dist.log(make_msg(spdlog::level::info, "msg2"));

    REQUIRE(sink1->msg_counter() == 1);
    REQUIRE(sink2->msg_counter() == 2);
}

TEST_CASE("dist_sink set_sinks replaces the sinks", "[dist_sink]") {
    auto old_sink = std::make_shared<test_sink_st>();
    auto new_sink = std::make_shared<test_sink_st>();
    dist_sink_st dist({old_sink});

    dist.set_sinks({new_sink});
    dist.log(make_msg(spdlog::level::info, "msg"));

    REQUIRE(dist.sinks().size() == 1);
    REQUIRE(old_sink->msg_counter() == 0);
    REQUIRE(new_sink->msg_counter() == 1);
}

TEST_CASE("dist_sink honors sub sink levels", "[dist_sink]") {
    auto low_sink = std::make_shared<test_sink_st>();
    auto high_sink = std::make_shared<test_sink_st>();
    high_sink->set_level(spdlog::level::err);
    dist_sink_st dist({low_sink, high_sink});

    REQUIRE(high_sink->level() == spdlog::level::err);
    REQUIRE(high_sink->should_log(spdlog::level::critical));
    REQUIRE_FALSE(high_sink->should_log(spdlog::level::warn));

    dist.log(make_msg(spdlog::level::warn, "warn"));
    dist.log(make_msg(spdlog::level::err, "err"));

    REQUIRE(low_sink->msg_counter() == 2);
    REQUIRE(high_sink->msg_counter() == 1);
}

TEST_CASE("dist_sink honors its own level", "[dist_sink]") {
    auto sink = std::make_shared<test_sink_st>();
    dist_sink_st dist({sink});
    dist.set_level(spdlog::level::err);

    dist.log(make_msg(spdlog::level::info, "filtered by logger, not by sink"));
    REQUIRE(sink->msg_counter() == 1);  // sink::log() does not filter by itself
    REQUIRE_FALSE(dist.should_log(spdlog::level::info));
}

TEST_CASE("dist_sink flush propagates", "[dist_sink]") {
    auto sink1 = std::make_shared<test_sink_st>();
    auto sink2 = std::make_shared<test_sink_st>();
    dist_sink_st dist({sink1, sink2});

    dist.flush();

    REQUIRE(sink1->flush_counter() == 1);
    REQUIRE(sink2->flush_counter() == 1);
}

TEST_CASE("dist_sink set_pattern propagates", "[dist_sink]") {
    auto sink = std::make_shared<test_sink_st>();
    dist_sink_st dist({sink});

    dist.set_pattern("*** %v ***");
    dist.log(make_msg(spdlog::level::info, "hello"));

    REQUIRE(sink->lines().size() == 1);
    REQUIRE(sink->lines()[0] == "*** hello ***");
}

TEST_CASE("dist_sink set_formatter propagates", "[dist_sink]") {
    auto sink = std::make_shared<test_sink_st>();
    dist_sink_st dist({sink});

    dist.set_formatter(spdlog::details::make_unique<spdlog::pattern_formatter>("[%v]"));
    dist.log(make_msg(spdlog::level::info, "hello"));

    REQUIRE(sink->lines().size() == 1);
    REQUIRE(sink->lines()[0] == "[hello]");
}

TEST_CASE("dist_sink nested in a logger", "[dist_sink]") {
    auto sink = std::make_shared<test_sink_st>();
    auto dist = std::make_shared<dist_sink_st>();
    dist->add_sink(sink);
    dist->add_sink(std::make_shared<spdlog::sinks::null_sink_st>());

    spdlog::logger logger("dist", dist);
    logger.set_level(spdlog::level::warn);
    logger.info("dropped by the logger");
    logger.error("kept");
    logger.flush();

    REQUIRE(sink->msg_counter() == 1);
    REQUIRE(sink->flush_counter() == 1);
}
