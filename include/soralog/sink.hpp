/**
 * Copyright Soramitsu Co., 2021-2023
 * Copyright Quadrivium Co., 2023
 * All Rights Reserved
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <algorithm>
#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <fmt/format.h>

#include <soralog/event.hpp>
#include <soralog/event_queue.hpp>

// <windows.h> defines macros ERROR and IGNORE, named like values used here:
// hide them for this header and restore after, whatever the include order
#pragma push_macro("ERROR")
#pragma push_macro("IGNORE")
#undef ERROR
#undef IGNORE

#ifdef NDEBUG
#define IF_RELEASE true
#else
#define IF_RELEASE false
#endif

#if not defined(LIKELY_IF)
#if __cplusplus >= 202002L
#define LIKELY_IF(x) [[likely]] if (x)
#elif defined(__has_builtin)
#if __has_builtin(__builtin_expect)
#define LIKELY_IF(x) if (__builtin_expect((x), 1))
#else
#define LIKELY_IF(x) if (x)
#endif
#else
#define LIKELY_IF(x) if (x)
#endif
#endif

namespace soralog {

  /**
   * @class Sink
   * @brief Base class for all log sinks.
   *
   * Accumulates events in an event queue and flushes them to the destination
   * when needed. Putting an event takes no lock; the first event of a thread
   * into the sink, a flush request when the queue fills up and logging with
   * zero latency may lock or wait.
   */
  class Sink {
   public:
    /**
     * @enum ThreadInfoType
     * @brief Defines how thread info is logged.
     */
    enum class ThreadInfoType : uint8_t {
      NONE,  ///< Do not log thread info
      NAME,  ///< Log thread name
      ID     ///< Log thread ID
    };

    /**
     * @enum AtFaultReactionType
     * @brief Defines behavior on logging failure.
     */
    enum class AtFaultReactionType : uint8_t {
      WAIT,       ///< Retry writing
      TERMINATE,  ///< Exit process with error
      IGNORE      ///< Drop messages and continue
    };

    Sink() = delete;
    Sink(const Sink &) = delete;
    Sink(Sink &&) noexcept = delete;
    virtual ~Sink() = default;
    Sink &operator=(const Sink &) = delete;
    Sink &operator=(Sink &&) noexcept = delete;

    /**
     * @brief Constructs a Sink instance.
     * @param name Sink name.
     * @param level Minimum log level.
     * @param thread_info_type Thread info logging type.
     * @param ring_capacity Capacity of a ring of the event queue, in events:
     * of the only ring, or of each ring with a ring per thread (see
     * SORALOG_RING_PER_THREAD).
     * @param max_message_length Max log message length.
     * @param max_buffer_size Max buffer size.
     * @param latency Maximum write delay, in milliseconds.
     * @param at_fault Reaction on write failure.
     * @param with_source_location Whether to write the place of a logging
     * call, as "file:line": the macros give it.
     */
    Sink(std::string name,
         Level level,
         ThreadInfoType thread_info_type,
         size_t ring_capacity,
         size_t max_message_length,
         size_t max_buffer_size,
         size_t latency,
         AtFaultReactionType at_fault,
         bool with_source_location = false)
        : name_(std::move(name)),
          level_(level),
          thread_info_type_(thread_info_type),
          with_source_location_(with_source_location),
          max_message_length_(max_message_length),
          max_buffer_size_(max_buffer_size),
          latency_(latency),
          at_fault_(at_fault),
          events_(ring_capacity, max_message_length) {
      // Auto-fix buffer size: room for two messages, and at least for the
      // longest line (sizeof(Event) covers its prefix; the place of the call
      // and the message are added on top)
      const size_t least =
          std::max(max_message_length * 2,
                   sizeof(Event) + max_message_length + kMaxSourceLength);
      if (max_buffer_size_ < least) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
        const_cast<size_t &>(max_buffer_size_) = least;
      }
    }

    /**
     * @brief Constructs a composite sink forwarding to other sinks.
     * @param name Sink name.
     * @param level Minimum log level.
     * @param sinks List of underlying sinks.
     */
    Sink(std::string name,
         Level level,
         std::vector<std::shared_ptr<Sink>> sinks)
        : name_(std::move(name)),
          level_(level),
          thread_info_type_(),
          with_source_location_(),
          max_message_length_(),
          max_buffer_size_(),
          latency_(),
          at_fault_(),
          events_(1, 0),  // Unused: events go to the underlying sinks
          underlying_sinks_(std::move(sinks)) {};

    /**
     * @brief Gets the sink name.
     * @return Sink name.
     */
    const std::string &name() const noexcept {
      return name_;
    }

    /**
     * @brief Gets the minimum log level accepted by this sink.
     * @return Minimum log level.
     */
    Level level() const noexcept {
      return level_;
    }

    /**
     * @brief Logs an event.
     * @tparam Format Format string type.
     * @tparam Args Additional argument types.
     * @param name Logger name.
     * @param level Log level.
     * @param format Format string.
     * @param args Formatting arguments.
     */
    template <typename Format, typename... Args>
    void push(std::string_view name,
              Level level,
              const Format &format,
              const Args &...args) noexcept(IF_RELEASE) {
      push(nullptr, name, level, format, args...);
    }

    /**
     * @brief Logs an event with the place of the logging call.
     * @tparam Format Format string type.
     * @tparam Args Additional argument types.
     * @param location Place of the call, or nullptr; the name of its file
     * must be in static storage, the rest is copied.
     * @param name Logger name.
     * @param level Log level.
     * @param format Format string.
     * @param args Formatting arguments.
     */
    template <typename Format, typename... Args>
    void push(const SourceLocation *location,
              std::string_view name,
              Level level,
              const Format &format,
              const Args &...args) noexcept(IF_RELEASE) {
      if (level_ < level or level == Level::OFF or level == Level::IGNORE) {
        return;
      }
      if (underlying_sinks_.empty()) {
        // The slot of an event is requested for writing ahead of the writes:
        // in a ring of the thread, the next slot right after publishing, as
        // it is going to be the thread's own as well; in a shared ring, where
        // it may be another thread's, the rest of the slot right after
        // claiming it
        constexpr bool kShared = decltype(events_)::kShared;
        auto &ring = events_.ring();
        size_t position = 0;
        for (size_t attempt = 0;; ++attempt) {
          {
            auto node =
                ring.put<kShared ? kPrefetchBytes : 0>(name,
                                                       thread_info_type_,
                                                       level,
                                                       location,
                                                       format,
                                                       max_message_length_,
                                                       args...);

            // Event is queued successfully
            LIKELY_IF((bool)node) {
              position = node.position();
              break;
            }
          }
          // Buffer full: get it drained and retry. async_flush() wakes the
          // worker or, without one, drains here unless another thread does;
          // after a short spin give way to the draining thread. The last
          // resort is drain(): it waits for that thread and drains the rest
          // here, which matters when the worker itself logs
          if (attempt >= 1024) {
            drain();
          } else {
            if (attempt >= 64) {
              std::this_thread::yield();
            }
            async_flush();
          }
        }
        if constexpr (not kShared) {
          ring.prefetch(position + 1, 0, kPrefetchBytes);
        }

        // Flush right away at zero latency. Otherwise wake the worker in
        // advance, before the queue is full and producers have to flush it
        // themselves: once it holds about 80% of the capacity of a ring, as
        // estimated by the ring of this thread times the number of rings.
        // The fill is read at every few positions of the ring only, since it
        // reads the counters that its producers and the consumer write
        if (latency_ == std::chrono::milliseconds::zero()) {
          flush();
        } else if ((position & fill_check_mask_) == 0
                   and ring.size() * events_.rings()
                           >= fillThreshold(ring.capacity())) {
          async_flush();
        }
      } else {
        for (const auto &sink : underlying_sinks_) {
          sink->push(location, name, level, format, args...);
        }
      }
    }

    /**
     * @brief Writes queued events to the destination; returns when those
     * queued before the call are written.
     */
    virtual void flush() noexcept = 0;

    /**
     * @brief Requests writing queued events, does not wait for it.
     */
    virtual void async_flush() noexcept = 0;

    /**
     * @brief Writes queued events; returns when those queued before the
     * call are written.
     */
    virtual void sync_flush() noexcept = 0;

    /**
     * @brief Performs log data rotation (e.g., reopens log files).
     */
    virtual void rotate() noexcept = 0;

   protected:
    /// Longest name of a file written as the place of a call: a longer one
    /// is cut
    static constexpr size_t kMaxSourceFileLength = 32;

    /// Room for the place of a call in a line: the file, ':', the line and a
    /// separator
    static constexpr size_t kMaxSourceLength = kMaxSourceFileLength + 16;

    /**
     * @brief Writes the place of the call of an event as "file:line", if the
     * sink is set to write it and the call gave it.
     * @param ptr Where to write; moved past what is written, at most
     * kMaxSourceLength - 2 bytes, the separator is not written.
     * @param event The event.
     * @return Whether anything was written.
     */
    bool put_source(char *&ptr, const Event &event) const noexcept {
      if (not with_source_location_) {
        return false;
      }
      auto location = event.location();
      if (not location) {
        return false;
      }
      auto file = location->file.substr(0, kMaxSourceFileLength);
      std::memcpy(ptr, file.data(), file.size());
      // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic)
      ptr += file.size();
      *ptr++ = ':';  // NOLINT(cppcoreguidelines-pro-bounds-pointer-arithmetic)
      ptr = fmt::format_to(ptr, "{}", location->line);
      return true;
    }

    /**
     * @brief Takes the queued events out of the queue to make room in it;
     * returns when those queued before the call are taken, written or not.
     * By default, flush().
     */
    virtual void drain() noexcept {
      flush();
    }

    /**
     * @brief Takes the next event unless the limit is exhausted.
     *
     * Calls must not overlap: one thread takes events at a time, as the
     * event queue requires. The event is valid until the next call, not as
     * long as the returned reference is kept: with a ring per thread the
     * reference does not hold the slot. Take events until nothing is
     * returned: the call that finds the limit exhausted frees the slots of
     * the events taken.
     *
     * @param limit Number of events still allowed to take; decremented on
     * each call, even if nothing is taken.
     * @return The event, or nothing if the limit is exhausted, there is no
     * published event, the next event is not published yet, or with a ring
     * per thread the events are held back for the order of time.
     */
    EventQueue<Event, Event::Order>::Ref take_event(size_t &limit) noexcept(
        IF_RELEASE) {
      if (limit == 0) {
        // The consumer stops: free the slots of the events it has taken
        events_.release();
        return {};
      }
      --limit;
      return events_.get();
    }

    // NOLINTBEGIN(cppcoreguidelines-non-private-member-variables-in-classes)
    const std::string name_;                   ///< Sink name.
    Level level_;                              ///< Minimum accepted log level.
    const ThreadInfoType thread_info_type_;    ///< Thread info logging type.
    const bool with_source_location_;          ///< Write call places.
    const size_t max_message_length_;          ///< Max message length.
    const size_t max_buffer_size_;             ///< Max buffer size.
    const std::chrono::milliseconds latency_;  ///< Max write delay.
    const AtFaultReactionType at_fault_;       ///< Behavior on write failure.
    EventQueue<Event, Event::Order> events_;   ///< Event queue.
    const std::vector<std::shared_ptr<Sink>> underlying_sinks_{};  ///< Sinks.
    // NOLINTEND(cppcoreguidelines-non-private-member-variables-in-classes)

   private:
    /// Longest interval, in positions, between reads of the buffer fill
    static constexpr size_t kFillCheckInterval = 16;

    /// Bytes of a slot requested for writing ahead of the writes: an event
    /// with a short message takes about as much
    static constexpr size_t kPrefetchBytes = 256;

    /**
     * @brief Gets the fill of the buffer at which the worker is woken up.
     * @param capacity Buffer capacity.
     * @return Number of events.
     */
    static constexpr size_t fillThreshold(size_t capacity) noexcept {
      return capacity * 4 / 5;
    }

    /**
     * @brief Gets the mask of positions after which the fill is read.
     *
     * The interval is a power of two not above the room left over the
     * threshold: the fill reaches the threshold at some position, and at the
     * next checked one the buffer is not full yet. A full buffer does not
     * depend on this: push() requests a flush when put() fails.
     *
     * @param capacity Buffer capacity.
     * @return Mask: the fill is read after the positions it is zero for.
     */
    static constexpr size_t fillCheckMask(size_t capacity) noexcept {
      const size_t room = capacity - fillThreshold(capacity);
      size_t interval = 1;
      while (interval * 2 <= room and interval * 2 <= kFillCheckInterval) {
        interval *= 2;
      }
      return interval - 1;
    }

    /// Mask of positions of a ring after which the fill is read, see
    /// fillCheckMask()
    const size_t fill_check_mask_ = fillCheckMask(events_.ring_capacity());
  };

}  // namespace soralog

#undef LIKELY_IF

#pragma pop_macro("IGNORE")
#pragma pop_macro("ERROR")
