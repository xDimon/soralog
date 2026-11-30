/**
 * Copyright Soramitsu Co., 2021-2023
 * Copyright Quadrivium Co., 2023
 * All Rights Reserved
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file compare_bqlog.cpp
 * @brief BqLog under the comparison load: an async log object, its buffer
 * blocking when full, a text file appender; BqLog's worker thread formats
 * and writes.
 *
 * BqLog names its files itself, "<file_name>_<index>.log", and opens one at
 * the first entry. Each target gives the appender a new file name, so the
 * file is "<file_name>_1.log", and puts a symbolic link to it at the path
 * the runner reads; the runner opens that path again until it can. The log
 * object is created once by name and reconfigured by each target.
 */

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>
#include <system_error>

#include <bq_log/bq_log.h>

#include "compare_runner.hpp"

namespace {

  /// Messages BqLog prints about itself: only warnings and errors are kept,
  /// on stderr, since the runner's output is a table.
  void BQ_STDCALL onConsole(uint64_t,
                            int32_t,
                            bq::log_level level,
                            const char *text,
                            int32_t length) {
    if (level >= bq::log_level::warning) {
      std::fprintf(stderr, "BqLog: %.*s\n", static_cast<int>(length), text);
    }
  }

  /// The file of the last target: it stays after the target for the
  /// runner's check and is removed by the next target or at exit.
  std::filesystem::path last_file;

  void removeLastFile() {
    std::error_code ec;
    std::filesystem::remove(last_file, ec);
  }

  struct BqlogTarget {
    explicit BqlogTarget(const bench::compare::Options &opt) {
      // Without a file to check, the output goes to a temporary directory
      const bool check = opt.sink_path != "/dev/null";
      const auto base =
          check ? std::filesystem::absolute(opt.sink_path)
                : std::filesystem::temp_directory_path() / "compare_bqlog";
      static size_t targets = 0;
      const auto prefix = base.string() + ".bqlog" + std::to_string(++targets);
      removeLastFile();
      last_file = prefix + "_1.log";
      if (check) {
        std::filesystem::create_symlink(last_file, opt.sink_path);
      }

      // BqLog's line layout is fixed: time with milliseconds, thread, level,
      // message; it has no logger name
      std::string config =
          "appenders_config.file.type=text_file\n"
          "appenders_config.file.levels=[all]\n"
          "appenders_config.file.time_zone=localtime\n"
          "appenders_config.file.file_name="
          + prefix
          + "\n"
            "appenders_config.file.enable_rolling_log_file=false\n"
            "appenders_config.file.max_file_size=0\n"
            "log.thread_mode=async\n"
            "log.buffer_policy_when_full=block\n"
            "log.worker_interval_ms="
          + std::to_string(opt.latency_ms) + "\n";
      if (opt.buffer_size) {
        config += "appenders_config.file.write_cache_size="
                + std::to_string(*opt.buffer_size) + "\n";
      }
      log = std::make_unique<bq::log>(bq::log::create_log("benchmark", config));
      if (not log->is_valid()) {
        std::fprintf(stderr, "BqLog: create_log failed\n");
        std::exit(EXIT_FAILURE);
      }
    }

    ~BqlogTarget() {
      log->force_flush();
    }

    void push(std::string_view message) {
      log->info("{}", message);
    }

    void flush() {
      log->force_flush();
    }

    std::unique_ptr<bq::log> log;
  };

}  // namespace

int main(int argc, char **argv) {
  const auto opt = bench::compare::parse(argc, argv);
  bq::log::register_console_callback(onConsole);

  const std::string settings =
      "async log object, buffer of the default size, blocking when full; "
      "BqLog's worker thread formats and writes, sleeping up to "
      + std::to_string(opt.latency_ms)
      + " ms when idle (worker_interval_ms); file write cache "
      + (opt.buffer_size ? std::to_string(*opt.buffer_size) + " B"
                         : "default")
      + "; fixed line layout, time in ms, no logger name; --capacity and "
        "--message-length not applicable";
  const std::string version = bq::log::get_version().c_str();
  const int rc = bench::compare::run(opt, "bqlog", version, settings, [&] {
    return std::make_unique<BqlogTarget>(opt);
  });
  removeLastFile();
  return rc;
}
