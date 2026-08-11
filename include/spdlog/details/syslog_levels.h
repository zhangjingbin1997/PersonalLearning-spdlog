// Copyright(c) 2015-present, Gabi Melman & spdlog contributors.
// Distributed under the MIT License (http://opensource.org/licenses/MIT)

#pragma once

#include <spdlog/common.h>

#include <array>
#include <syslog.h>

// Mapping of spdlog levels to syslog priorities, shared by the syslog and systemd sinks.

SPDLOG_NAMESPACE_BEGIN
namespace details {

using syslog_levels_array = std::array<int, 7>;

inline syslog_levels_array default_syslog_levels() {
    return {{/* spdlog::level::trace      */ LOG_DEBUG,
             /* spdlog::level::debug      */ LOG_DEBUG,
             /* spdlog::level::info       */ LOG_INFO,
             /* spdlog::level::warn       */ LOG_WARNING,
             /* spdlog::level::err        */ LOG_ERR,
             /* spdlog::level::critical   */ LOG_CRIT,
             /* spdlog::level::off        */ LOG_INFO}};
}

}  // namespace details
SPDLOG_NAMESPACE_END
