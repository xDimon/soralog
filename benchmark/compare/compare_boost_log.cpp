/**
 * Copyright Soramitsu Co., 2021-2023
 * Copyright Quadrivium Co., 2023
 * All Rights Reserved
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file compare_boost_log.cpp
 * @brief Boost.Log under the comparison load: a severity logger shared by
 * the producers, which build the record on their own threads, and an
 * asynchronous sink with a bounded queue that blocks when full, whose
 * feeding thread formats and writes the record to a file stream.
 *
 * The sink's flush() interrupts the queue, and producers waiting for room in
 * it then drop their record (block_on_overflow::interrupt). So the periodic
 * flush of the latency only flushes the stream, under the lock of the
 * backend; the sink's flush() is called by the runner, when no producer
 * logs.
 */

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <fstream>
#include <iomanip>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <boost/core/null_deleter.hpp>
#include <boost/log/attributes/clock.hpp>
#include <boost/log/core.hpp>
#include <boost/log/expressions.hpp>
#include <boost/log/sinks/async_frontend.hpp>
#include <boost/log/sinks/block_on_overflow.hpp>
#include <boost/log/sinks/bounded_fifo_queue.hpp>
#include <boost/log/sinks/text_ostream_backend.hpp>
#include <boost/log/sources/record_ostream.hpp>
#include <boost/log/sources/severity_logger.hpp>
#include <boost/log/support/date_time.hpp>
#include <boost/log/trivial.hpp>
#include <boost/version.hpp>

#include "compare_runner.hpp"

namespace {

  namespace logging = boost::log;
  namespace expr = boost::log::expressions;

  // The queue is a template argument: the runner's default capacity
  constexpr size_t kQueueRecords = 2048;

  using Backend = logging::sinks::text_ostream_backend;
  using Sink = logging::sinks::asynchronous_sink<
      Backend,
      logging::sinks::bounded_fifo_queue<kQueueRecords,
                                         logging::sinks::block_on_overflow>>;
  using Logger =
      logging::sources::severity_logger_mt<logging::trivial::severity_level>;

  struct BoostLogTarget {
    explicit BoostLogTarget(const bench::compare::Options &opt) {
      if (opt.buffer_size) {
        buffer_.resize(*opt.buffer_size);
        file_->rdbuf()->pubsetbuf(buffer_.data(),
                                  static_cast<std::streamsize>(buffer_.size()));
      }
      file_->open(opt.sink_path, std::ios::out | std::ios::trunc);
      auto backend = boost::make_shared<Backend>();
      backend->add_stream(
          boost::shared_ptr<std::ostream>(file_.get(), boost::null_deleter()));
      backend->auto_flush(false);
      sink_ = boost::make_shared<Sink>(backend);
      // Same line layout as soralog's file sink
      sink_->set_formatter(expr::stream
                           << expr::format_date_time<boost::posix_time::ptime>(
                                  "TimeStamp", "%y.%m.%d %H:%M:%S.%f")
                           << "  " << std::left << std::setw(8)
                           << logging::trivial::severity << "  benchmark  "
                           << expr::smessage);
      logging::core::get()->add_sink(sink_);
      logger_.add_attribute("TimeStamp", logging::attributes::local_clock());

      if (opt.latency_ms != 0) {
        const auto interval = std::chrono::milliseconds(opt.latency_ms);
        flusher_ = std::thread([this, interval] {
          std::unique_lock lock(mutex_);
          while (not stop_) {
            if (not cv_.wait_for(lock, interval, [this] { return stop_; })) {
              sink_->locked_backend()->flush();
            }
          }
        });
      }
    }

    ~BoostLogTarget() {
      {
        std::lock_guard lock(mutex_);
        stop_ = true;
      }
      cv_.notify_one();
      if (flusher_.joinable()) {
        flusher_.join();
      }
      logging::core::get()->remove_sink(sink_);
      sink_->stop();
      sink_->flush();
      sink_.reset();
      file_->close();
    }

    void push(std::string_view message) {
      BOOST_LOG_SEV(logger_, logging::trivial::info) << message;
    }

    /// Returns when the feeding thread has written every queued record and
    /// flushed the stream; called only when no producer logs (see above).
    void flush() {
      sink_->flush();
    }

    std::vector<char> buffer_;
    std::unique_ptr<std::ofstream> file_ = std::make_unique<std::ofstream>();
    boost::shared_ptr<Sink> sink_;
    Logger logger_;
    std::mutex mutex_;
    std::condition_variable cv_;
    bool stop_ = false;
    std::thread flusher_;
  };

}  // namespace

int main(int argc, char **argv) {
  const auto opt = bench::compare::parse(argc, argv);
  const std::string version = std::to_string(BOOST_VERSION / 100000) + "."
                            + std::to_string(BOOST_VERSION / 100 % 1000) + "."
                            + std::to_string(BOOST_VERSION % 100);
  const std::string settings =
      "severity_logger_mt shared by the producers; asynchronous_sink, "
      "bounded_fifo_queue of "
      + std::to_string(kQueueRecords)
      + " records (compile-time), block_on_overflow; the feeding thread "
        "formats and writes to an ofstream; the stream flushed every "
      + std::to_string(opt.latency_ms) + " ms; stream buffer "
      + (opt.buffer_size ? std::to_string(*opt.buffer_size) + " B"
                         : "default")
      + "; --capacity and --message-length not applicable";
  return bench::compare::run(opt, "boost.log", version, settings, [&] {
    return std::make_unique<BoostLogTarget>(opt);
  });
}
