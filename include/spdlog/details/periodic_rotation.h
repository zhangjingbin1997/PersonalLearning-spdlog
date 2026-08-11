// Copyright(c) 2015-present, Gabi Melman & spdlog contributors.
// Distributed under the MIT License (http://opensource.org/licenses/MIT)

#pragma once

#include <spdlog/common.h>
#include <spdlog/details/circular_q.h>
#include <spdlog/details/os.h>

#include <cerrno>
#include <chrono>
#include <ctime>
#include <string>
#include <utility>
#include <vector>

// Utilities shared by the time based rotating sinks (daily/hourly file sinks).

SPDLOG_NAMESPACE_BEGIN
namespace details {

// Local calendar time of the given time point.
inline tm local_tm(log_clock::time_point tp) { return os::localtime(log_clock::to_time_t(tp)); }

// Keeps the names of the last max_files rotated files and removes the oldest
// one once that limit is exceeded.
class rotated_filenames_q {
public:
    explicit rotated_filenames_q(uint16_t max_files)
        : max_files_(max_files) {
        if (max_files_ > 0) {
            filenames_q_ = circular_q<filename_t>(static_cast<size_t>(max_files_));
        }
    }

    // Fill the queue with the files of the previous rotations that still exist,
    // going back in time by rotation_period for each of them.
    template <typename FileNameCalc>
    void scan_existing(const filename_t &base_filename, log_clock::duration rotation_period) {
        std::vector<filename_t> filenames;
        auto now = log_clock::now();
        while (filenames.size() < max_files_) {
            auto filename = FileNameCalc::calc_filename(base_filename, local_tm(now));
            if (!os::path_exists(filename)) {
                break;
            }
            filenames.emplace_back(std::move(filename));
            now -= rotation_period;
        }
        for (auto iter = filenames.rbegin(); iter != filenames.rend(); ++iter) {
            filenames_q_.push_back(std::move(*iter));
        }
    }

    // Remember current_file and delete the file max_files rotations ago.
    // sink_name is used in the error message (e.g. "daily", "hourly").
    // Throw spdlog_ex on failure to delete the old file.
    void rotate(filename_t current_file, const char *sink_name) {
        if (max_files_ == 0) {
            return;
        }
        if (filenames_q_.full()) {
            auto old_filename = std::move(filenames_q_.front());
            filenames_q_.pop_front();
            if (os::remove_if_exists(old_filename) != 0) {
                filenames_q_.push_back(std::move(current_file));
                throw_spdlog_ex(std::string("Failed removing ") + sink_name + " file " +
                                    os::filename_to_str(old_filename),
                                errno);
            }
        }
        filenames_q_.push_back(std::move(current_file));
    }

private:
    uint16_t max_files_;
    circular_q<filename_t> filenames_q_;
};

}  // namespace details
SPDLOG_NAMESPACE_END
