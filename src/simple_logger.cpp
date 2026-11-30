/**
 * Copyright Quadrivium LLC
 * All Rights Reserved
 * SPDX-License-Identifier: Apache-2.0
 */

#include <soralog/simple_logger.hpp>

#include <cstdlib>
#include <filesystem>
#include <mutex>
#include <optional>

#include <soralog/impl/sink_to_console.hpp>
#include <soralog/impl/sink_to_file.hpp>
#include <soralog/logging_system.hpp>

namespace soralog {

  namespace {

    /// The logging system of simpleLogger() and its guard
    struct SimpleSystem {
      LoggingSystem system;  // Set up by hand, configured already
      std::mutex mutex;
    };

    SimpleSystem &simpleSystem() {
      // Never destroyed: lines logged from destructors of static objects
      // still find it; its sinks are flushed at exit by the handler that
      // simpleLogger() registers in the module of its caller
      // NOLINTNEXTLINE(cppcoreguidelines-owning-memory)
      static auto *simple = new SimpleSystem;
      return *simple;
    }

    /// A path given in UTF-8, the encoding of the other paths of soralog
    std::filesystem::path pathOf(std::string_view target) {
      // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
      const auto *begin = reinterpret_cast<const char8_t *>(target.data());
      return {std::u8string(begin, target.size())};
    }

  }  // namespace

  void detail::flushSimpleLoggers() noexcept {
    simpleSystem().system.callFlushForAllSinks();
  }

  std::shared_ptr<Logger> detail::makeSimpleLogger(std::string name,
                                                   Level level,
                                                   std::string_view target) {
    auto &simple = simpleSystem();
    std::scoped_lock lock(simple.mutex);
    auto &system = simple.system;

    const std::string sink_name(target);
    const auto group_name = "simple: " + sink_name;
    if (system.getGroup(group_name) == nullptr) {
      constexpr bool with_source_location = true;
      if (target == "stdout" or target == "stderr") {
        system.makeSink<SinkToConsole>(sink_name,
                                       Level::TRACE,
                                       target == "stderr"
                                           ? SinkToConsole::Stream::STDERR
                                           : SinkToConsole::Stream::STDOUT,
                                       std::nullopt,  // Color: automatic
                                       Sink::ThreadInfoType::NONE,
                                       std::nullopt,
                                       std::nullopt,
                                       std::nullopt,
                                       std::nullopt,
                                       std::nullopt,
                                       with_source_location);
      } else {
        system.makeSink<SinkToFile>(sink_name,
                                    Level::TRACE,
                                    pathOf(target),
                                    Sink::ThreadInfoType::NONE,
                                    std::nullopt,
                                    std::nullopt,
                                    std::nullopt,
                                    std::nullopt,
                                    std::nullopt,
                                    with_source_location);
      }
      system.makeGroup(group_name, std::nullopt, sink_name, Level::TRACE);
    }
    return system.getLogger(std::move(name), group_name, level);
  }

}  // namespace soralog
