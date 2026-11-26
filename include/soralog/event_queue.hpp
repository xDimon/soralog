/**
 * Copyright Soramitsu Co., 2021-2023
 * Copyright Quadrivium Co., 2023
 * All Rights Reserved
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <mutex>
#include <new>
#include <stdexcept>
#include <type_traits>

#include <soralog/circular_buffer.hpp>

/**
 * @brief Queues of events between the threads logging into a sink and the
 * thread writing the events out.
 *
 * Both queues offer a sink the same interface:
 *  - a producer takes the ring of its thread by ring() and puts into it;
 *  - the consumer, one thread at a time, takes events by get(), and calls
 *    release() when it stops taking them before get() has returned nothing;
 *  - size(), capacity(), has_ready(), rings() and ring_capacity() may be
 *    called from any thread; has_ready() tells whether a published element
 *    is not taken yet, see the queues for what else it counts.
 *
 * SORALOG_RING_PER_THREAD selects the queue of the sinks: a ring per
 * producer thread on 64-bit ARM, where the shared counter of one ring
 * limits several producers, and one shared ring elsewhere. It changes the
 * layout of Sink: the library and its users must be built with one value.
 */

#ifndef SORALOG_RING_PER_THREAD
#if defined(__aarch64__) or defined(__arm64__) or defined(_M_ARM64)
#define SORALOG_RING_PER_THREAD 1
#else
#define SORALOG_RING_PER_THREAD 0
#endif
#endif

// Keeps the slow path of a producer out of line, so that the fast path is
// inlined into the caller
#if defined(__has_attribute)
#if __has_attribute(noinline)
#define SORALOG_NOINLINE __attribute__((noinline))
#endif
#endif
#ifndef SORALOG_NOINLINE
#if defined(_MSC_VER)
#define SORALOG_NOINLINE __declspec(noinline)
#else
#define SORALOG_NOINLINE
#endif
#endif

namespace soralog {

  /**
   * @class SharedRing
   * @brief Event queue of one ring shared by all producers.
   *
   * The ring is a CircularBuffer: producers claim positions by CAS on its
   * counter, the consumer takes events one by one. The order of events is the
   * order in which producers have claimed their slots.
   *
   * @tparam T Element type.
   */
  template <typename T>
  class SharedRing final {
   public:
    using Ring = CircularBuffer<T>;
    /// Reference to a taken element; releases its slot when destroyed.
    using Ref = typename Ring::NodeRef;
    /// The threads put into one ring: the slots next to the one of a thread
    /// are written by others.
    static constexpr bool kShared = true;

    SharedRing() = delete;
    SharedRing(SharedRing &&) noexcept = delete;
    SharedRing(const SharedRing &) = delete;
    ~SharedRing() = default;
    SharedRing &operator=(SharedRing &&) noexcept = delete;
    SharedRing &operator=(const SharedRing &) = delete;

    /**
     * @param capacity Maximum number of elements.
     * @param padding Extra space after each element (e.g. for event text).
     * @throws std::invalid_argument if capacity is zero.
     */
    SharedRing(size_t capacity, size_t padding) : ring_(capacity, padding) {}

    /// The ring to put into: the only one.
    Ring &ring() noexcept {
      return ring_;
    }

    /// Takes the oldest published element, or nothing.
    Ref get() noexcept(IF_RELEASE) {
      return ring_.get();
    }

    /// The order needs no holding back: does nothing.
    void hold_back(bool /*hold*/) noexcept {}

    /// Nothing is ever held back.
    std::chrono::nanoseconds hold_time() const noexcept {
      return {};
    }

    /// Slots are released by references: does nothing.
    void release() noexcept {}

    /// Number of claimed positions, see CircularBuffer::size().
    size_t size() const noexcept {
      return ring_.size();
    }

    /// Maximum number of elements.
    size_t capacity() const noexcept {
      return ring_.capacity();
    }

    /// Whether a published element is not taken yet: get() would return it.
    bool has_ready() const noexcept {
      return ring_.has_ready();
    }

    /// Number of rings: one.
    size_t rings() const noexcept {
      return 1;
    }

    /// Maximum number of elements in a ring: all of them.
    size_t ring_capacity() const noexcept {
      return ring_.capacity();
    }

   private:
    Ring ring_;
  };

  namespace detail {

    /**
     * @class RingDirectory
     * @brief Which threads use which rings of a PerThreadRings queue.
     *
     * Every thread keeps the rings it uses in a cache of its own, by the
     * address and the number of the queue: the number is never reused,
     * unlike the address of a destroyed queue, and the address tells apart
     * queues numbered by different copies of the library, if a process has
     * several. A thread leaves its rings when it exits, unless their queue is
     * destroyed by then. The part independent of the element type.
     */
    class RingDirectory final {
     public:
      /// Maximum number of rings of one queue.
      static constexpr size_t kMaxRings = 16;

      RingDirectory();
      RingDirectory(RingDirectory &&) noexcept = delete;
      RingDirectory(const RingDirectory &) = delete;
      ~RingDirectory();
      RingDirectory &operator=(RingDirectory &&) noexcept = delete;
      RingDirectory &operator=(const RingDirectory &) = delete;

      /**
       * @brief Finds the ring of the calling thread in the thread cache.
       * @return The ring given to remember(), or nullptr.
       */
      void *find() const noexcept;

      /**
       * @brief Finds the ring of the calling thread among the queues which
       * have not fit into the thread cache.
       * @return The ring given to remember(), or nullptr.
       */
      void *findMore() const noexcept;

      /**
       * @brief Remembers the ring of the calling thread; the thread leaves it
       * when it exits. Without memory for the record the ring is not
       * remembered: the thread takes a ring anew next time.
       * @param index Index of the ring in the queue.
       * @param ring The ring.
       */
      void remember(size_t index, void *ring) noexcept;

      /**
       * @brief Takes for the calling thread a ring nobody uses.
       * @param count Number of rings in the queue.
       * @param index Gets the index of the ring taken.
       * @return False if every ring is in use.
       */
      bool takeFree(size_t count, size_t &index) noexcept {
        for (size_t i = 0; i < count; ++i) {
          // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-constant-array-index)
          auto &users = users_[i];
          uint32_t none = 0;
          if (users.load(std::memory_order_relaxed) == 0
              and users.compare_exchange_strong(
                  none, 1, std::memory_order_acq_rel)) {
            index = i;
            return true;
          }
        }
        return false;
      }

      /**
       * @brief Takes for the calling thread a new ring.
       * @param index Index of the ring, the next after the existing ones.
       */
      void takeNew(size_t index) noexcept {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-constant-array-index)
        users_[index].store(1, std::memory_order_release);
      }

      /**
       * @brief Joins the calling thread to the ring with the fewest users.
       * @param count Number of rings in the queue, nonzero.
       * @return Index of the ring.
       */
      size_t share(size_t count) noexcept {
        size_t index = 0;
        for (size_t i = 1; i < count; ++i) {
          // NOLINTBEGIN(cppcoreguidelines-pro-bounds-constant-array-index)
          if (users_[i].load(std::memory_order_relaxed)
              < users_[index].load(std::memory_order_relaxed)) {
            // NOLINTEND(cppcoreguidelines-pro-bounds-constant-array-index)
            index = i;
          }
        }
        // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-constant-array-index)
        users_[index].fetch_add(1, std::memory_order_acq_rel);
        return index;
      }

      /**
       * @brief A thread stops using a ring.
       * @param index Index of the ring.
       */
      void leave(size_t index) noexcept {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-constant-array-index)
        users_[index].fetch_sub(1, std::memory_order_acq_rel);
      }

      /// Number of the queue, unique in the process.
      uint64_t id() const noexcept {
        return id_;
      }

     private:
      /// Read by producers on every put
      const uint64_t id_;
      /// Threads using every ring; changed only when a thread takes or
      /// leaves a ring
      alignas(kCacheLine) std::array<std::atomic_uint32_t, kMaxRings> users_{};
    };

  }  // namespace detail

  /**
   * @class PerThreadRings
   * @brief Event queue with a ring per producer thread, merged by key.
   *
   * A thread takes a ring at its first put: one nobody uses, a new one, or,
   * when there are kMaxRings already or no memory for a new one, the ring
   * with the fewest users. Each ring is a CircularBuffer of the given
   * capacity: the first one is created with the queue, the others when
   * needed, and all are kept until the queue is destroyed; the ring of an
   * exited thread is taken by the next one. A thread keeps its ring while the
   * queue lives, so the events of one thread go out in the order they were
   * put.
   *
   * The consumer works in rounds. A round looks at up to kWindow published
   * slots of every ring, lets out in the order of keys those not newer than
   * the bound of the round, and the next round releases their slots together.
   * The bound is the key of the last event seen in a ring which may get more
   * events soon: its window is full, or a position after it is claimed but
   * not published yet. A ring with nothing claimed after its window bounds
   * nothing: the key is taken after a position is claimed (the element is
   * built in the claimed slot), and the claims are read after the windows of
   * all rings, so a later claim gets a later key than all the events seen.
   *
   * A ring with nothing published but a position claimed may get any key.
   * While hold_back(true) is set, events newer than kGrace before now are
   * kept back then: a producer publishes soon, unless it has been suspended.
   * hold_time() tells when they may go out.
   *
   * In a ring shared by several threads the keys follow the order of claims,
   * which is not quite the order of keys: a thread may be suspended between
   * claiming a position and taking the key. The clock may also be set back.
   * Either way a key in the window counts as the least of its own and those
   * after it: such a ring goes out in its order, and an event out of order
   * does not hold back the events after it.
   *
   * @tparam T Element type, trivially destructible.
   * @tparam Order Keys of elements, ascending in the order they go out:
   * static key(const T &), now() for an element created now, span() of a
   * time in keys and time() of a span of keys, as in Event::Order.
   */
  template <typename T, typename Order>
  class PerThreadRings final {
   public:
    using Ring = CircularBuffer<T>;
    /// A thread puts into a ring of its own while there are no more threads
    /// than rings: the next slot of its ring is going to be its own as well.
    static constexpr bool kShared = false;
    /// Maximum number of rings.
    static constexpr size_t kMaxRings = detail::RingDirectory::kMaxRings;
    /// Maximum number of slots of a ring looked at in a round.
    static constexpr size_t kWindow = 32;
    /// How long events wait for a producer which has claimed a position and
    /// not published it yet.
    static constexpr auto kGrace = std::chrono::microseconds(20);

    /**
     * @class Ref
     * @brief Reference to a taken element. Valid until the next call of
     * get() or release(): those release the slots taken before.
     */
    class Ref final {
     public:
      Ref() noexcept = default;
      Ref(Ref &&) noexcept = delete;
      Ref(const Ref &) = delete;
      ~Ref() = default;
      Ref &operator=(Ref &&) noexcept = delete;
      Ref &operator=(const Ref &) = delete;

      explicit Ref(const T &item) noexcept : item_(&item) {}

      const T &operator*() const noexcept(IF_RELEASE) {
        assert(item_);
        return *item_;
      }

      const T *operator->() const noexcept(IF_RELEASE) {
        assert(item_);
        return item_;
      }

      explicit operator bool() const noexcept {
        return item_ != nullptr;
      }

     private:
      const T *item_ = nullptr;
    };

    PerThreadRings() = delete;
    PerThreadRings(PerThreadRings &&) noexcept = delete;
    PerThreadRings(const PerThreadRings &) = delete;
    ~PerThreadRings() = default;
    PerThreadRings &operator=(PerThreadRings &&) noexcept = delete;
    PerThreadRings &operator=(const PerThreadRings &) = delete;

    /**
     * @param capacity Maximum number of elements in the ring of a thread.
     * @param padding Extra space after each element (e.g. for event text).
     * @throws std::invalid_argument if capacity is zero.
     */
    PerThreadRings(size_t capacity, size_t padding)
        : capacity_(checkCapacity(capacity)), padding_(padding) {
      // As a queue of one ring would: the memory is taken with the queue,
      // and a thread without memory for a ring of its own shares this one
      rings_[0] = std::make_unique<Ring>(capacity_, padding_);
      count_.store(1, std::memory_order_release);
    }

    /**
     * @brief Gets the ring of the calling thread, taking one at the first
     * call.
     * @return The ring to put into.
     */
    Ring &ring() noexcept {
      // The ring found last: a thread usually logs into one sink. A copy of
      // what the cache of the thread has, so it may be per module
      struct Found {
        const void *queue;
        uint64_t id;
        Ring *ring;
      };
      static thread_local Found last{nullptr, 0, nullptr};
      if (last.queue == this and last.id == directory_.id()) {
        return *last.ring;
      }
      auto *ring = static_cast<Ring *>(directory_.find());
      if (ring == nullptr) {
        ring = &take();
      }
      last = {this, directory_.id(), ring};
      return *ring;
    }

    /**
     * @brief Takes the next element in the order of keys.
     * @return The element, or nothing if nothing is published or what is
     * published is held back.
     */
    Ref get() noexcept {
      if (pending_ == 0 and not startRound()) {
        return {};
      }
      --pending_;
      // NOLINTBEGIN(cppcoreguidelines-pro-bounds-constant-array-index)
      const auto &run = cursors_[run_];
      if (run.next == run.end or key(run_, run.next) > run_limit_) {
        selectRun();
      }
      auto &cursor = cursors_[run_];
      return Ref(rings_[run_]->at(cursor.next++));
      // NOLINTEND(cppcoreguidelines-pro-bounds-constant-array-index)
    }

    /**
     * @brief Sets whether the consumer holds events back for a producer
     * which is publishing an older one; until changed.
     * @param hold True to hold back, false to let out all published events.
     */
    void hold_back(bool hold) noexcept {
      hold_ = hold;
      held_ = false;
    }

    /**
     * @brief Gets how long published events are held back, if the last
     * get() returned nothing because of that.
     * @return Time until the oldest of them may go out, at least 1 us; zero
     * if nothing is held back.
     */
    std::chrono::nanoseconds hold_time() const noexcept {
      if (not held_) {
        return {};
      }
      const auto left = held_key_ + Order::span(kGrace) - Order::now();
      return std::max<std::chrono::nanoseconds>(Order::time(left),
                                                std::chrono::microseconds(1));
    }

    /// Releases the slots of the elements taken so far.
    void release() noexcept {
      const auto count = count_.load(std::memory_order_acquire);
      for (size_t i = 0; i < count; ++i) {
        // NOLINTBEGIN(cppcoreguidelines-pro-bounds-constant-array-index)
        auto &ring = *rings_[i];
        const auto next = cursors_[i].next;
        // NOLINTEND(cppcoreguidelines-pro-bounds-constant-array-index)
        if (ring.head() != next) {
          ring.release(next);
        }
      }
    }

    /// Number of claimed positions in all rings, including taken elements
    /// whose slots are not released yet.
    size_t size() const noexcept {
      const auto count = count_.load(std::memory_order_acquire);
      size_t size = 0;
      for (size_t i = 0; i < count; ++i) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-constant-array-index)
        size += rings_[i]->size();
      }
      return size;
    }

    /// Maximum number of elements in all rings.
    size_t capacity() const noexcept {
      return kMaxRings * capacity_;
    }

    /// Whether a ring has a published element not released yet: get() would
    /// return it, unless it is held back, or it has been taken already and
    /// its slot is not released yet.
    bool has_ready() const noexcept {
      const auto count = count_.load(std::memory_order_acquire);
      for (size_t i = 0; i < count; ++i) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-constant-array-index)
        if (rings_[i]->has_ready()) {
          return true;
        }
      }
      return false;
    }

    /// Number of rings created.
    size_t rings() const noexcept {
      return count_.load(std::memory_order_acquire);
    }

    /// Maximum number of elements in a ring.
    size_t ring_capacity() const noexcept {
      return capacity_;
    }

   private:
    static constexpr size_t kNoRing = kMaxRings;
    static constexpr int64_t kNewest = std::numeric_limits<int64_t>::max();
    static constexpr int64_t kOldest = std::numeric_limits<int64_t>::min();
    static constexpr size_t kCacheLine = detail::kCacheLine;
    static_assert((kWindow & (kWindow - 1)) == 0, "kWindow is a power of two");

    /// What the consumer knows about a ring.
    struct Cursor {
      size_t next = 0;        ///< Next position to let out
      size_t end = 0;         ///< End of the positions this round lets out
      size_t seen = 0;        ///< End of the window looked at
      int64_t top = kOldest;  ///< Key of the last event seen
    };

    static size_t checkCapacity(size_t capacity) {
      if (capacity == 0) {
        throw std::invalid_argument(
            "Capacity of PerThreadRings must be positive");
      }
      return capacity;
    }

    /// Outcome of adding a ring.
    enum class Added : uint8_t {
      kAdded,   ///< The ring is added and taken by the calling thread
      kRaced,   ///< Another thread has added a ring meanwhile
      kFailed,  ///< No memory for the ring
    };

    /**
     * @brief Adds a ring for the calling thread.
     * @param count Number of rings the thread has seen, less than kMaxRings.
     * @return Whether the ring is added.
     */
    Added add(size_t count) noexcept {
      std::scoped_lock lock(mutex_);
      if (count_.load(std::memory_order_relaxed) != count) {
        return Added::kRaced;
      }
      try {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-constant-array-index)
        rings_[count] = std::make_unique<Ring>(capacity_, padding_);
      } catch (const std::bad_alloc &) {
        return Added::kFailed;
      }
      directory_.takeNew(count);
      count_.store(count + 1, std::memory_order_release);
      return Added::kAdded;
    }

    /// Takes a ring for the calling thread and remembers it.
    SORALOG_NOINLINE Ring &take() noexcept {
      if (auto *ring = static_cast<Ring *>(directory_.findMore())) {
        return *ring;
      }
      size_t index = 0;
      while (true) {
        const auto count = count_.load(std::memory_order_acquire);
        if (directory_.takeFree(count, index)) {
          break;
        }
        if (count < kMaxRings) {
          const auto added = add(count);
          if (added == Added::kAdded) {
            index = count;
            break;
          }
          if (added == Added::kRaced) {
            continue;  // Look at the ring added by another thread
          }
        }
        // No ring of its own: share one, there is one since construction
        index = directory_.share(count);
        break;
      }
      // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-constant-array-index)
      auto &ring = *rings_[index];
      directory_.remember(index, &ring);
      return ring;
    }

    int64_t &key(size_t ring, size_t pos) noexcept {
      // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-constant-array-index)
      return keys_[ring * kWindow + (pos & (kWindow - 1))];
    }

    /**
     * @brief Releases what the previous round has let out and prepares the
     * next one.
     * @return False if the round has nothing to let out.
     */
    bool startRound() noexcept {
      release();
      held_ = false;
      count_in_round_ = count_.load(std::memory_order_acquire);
      int64_t bound = kNewest;
      bool claimed = false;  // A ring has claimed, not published positions
      bool published = false;
      for (size_t i = 0; i < count_in_round_; ++i) {
        // NOLINTBEGIN(cppcoreguidelines-pro-bounds-constant-array-index)
        const auto &ring = *rings_[i];
        auto &cursor = cursors_[i];
        // NOLINTEND(cppcoreguidelines-pro-bounds-constant-array-index)
        auto pos = cursor.seen;
        while (pos - cursor.next < kWindow and ring.ready(pos)) {
          const auto k = Order::key(ring.at(pos));
          key(i, pos) = k;
          // An event older than those before it in the ring lowers their
          // keys: the ring goes out in its order, not held back behind them
          for (auto before = pos;
               before != cursor.next and key(i, before - 1) > k;
               --before) {
            key(i, before - 1) = k;
          }
          cursor.top = k;
          ++pos;
        }
        cursor.seen = pos;
      }
      // Claims are read after all windows: a position claimed later gets a
      // later key than every event seen, in whatever ring. A ring read before
      // the windows of the others could be claimed and get an older key
      // while they are looked at
      for (size_t i = 0; i < count_in_round_; ++i) {
        // NOLINTBEGIN(cppcoreguidelines-pro-bounds-constant-array-index)
        const auto &ring = *rings_[i];
        const auto &cursor = cursors_[i];
        // NOLINTEND(cppcoreguidelines-pro-bounds-constant-array-index)
        const auto pos = cursor.seen;
        if (pos != cursor.next) {
          published = true;
          // Later events of the ring are not older than those seen
          if (pos - cursor.next == kWindow or ring.tail() != pos) {
            bound = std::min(bound, cursor.top);
          }
        } else if (ring.tail() != pos) {
          claimed = true;
        }
      }
      // A ring added meanwhile may have a position claimed
      if (count_.load(std::memory_order_acquire) != count_in_round_) {
        claimed = true;
      }
      if (not published) {
        return false;
      }
      if (claimed and hold_) {
        bound = std::min(bound, Order::now() - Order::span(kGrace));
      }
      size_t total = 0;
      int64_t oldest = kNewest;
      for (size_t i = 0; i < count_in_round_; ++i) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-constant-array-index)
        auto &cursor = cursors_[i];
        auto end = cursor.next;
        while (end != cursor.seen and key(i, end) <= bound) {
          ++end;
        }
        cursor.end = end;
        total += end - cursor.next;
        if (cursor.next != cursor.seen) {
          oldest = std::min(oldest, key(i, cursor.next));
        }
      }
      if (total == 0) {
        // Only the hold could bound below every window
        held_ = true;
        held_key_ = oldest;
        return false;
      }
      pending_ = total;
      selectRun();
      return true;
    }

    /// Selects the ring with the oldest event to let out, and the key of
    /// the next oldest ring, up to which this one goes out in a row.
    void selectRun() noexcept {
      int64_t best = kNewest;
      int64_t second = kNewest;
      size_t ring = kNoRing;
      for (size_t i = 0; i < count_in_round_; ++i) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-constant-array-index)
        const auto &cursor = cursors_[i];
        if (cursor.next != cursor.end) {
          const auto k = key(i, cursor.next);
          if (k < best) {
            second = best;
            best = k;
            ring = i;
          } else if (k < second) {
            second = k;
          }
        }
      }
      run_ = ring;
      run_limit_ = second;
    }

    // Read by producers taking a ring, and by the consumer every round
    detail::RingDirectory directory_;
    const size_t capacity_;  ///< Capacity of a ring
    const size_t padding_;   ///< Padding of a ring
    std::mutex mutex_;       ///< Taken to add a ring
    std::array<std::unique_ptr<Ring>, kMaxRings> rings_{};
    std::atomic_size_t count_ = 0;  ///< Number of rings created

    // State of the consumer, on lines of its own: written for every event,
    // and producers must not miss the cache on it
    alignas(kCacheLine) std::array<Cursor, kMaxRings> cursors_{};
    size_t count_in_round_ = 0;  ///< Rings looked at in this round
    size_t pending_ = 0;         ///< Left to let out in this round
    size_t run_ = kNoRing;       ///< Ring being let out
    int64_t run_limit_ = 0;      ///< It goes out while not newer than this
    bool hold_ = false;          ///< Hold back for claimed positions
    bool held_ = false;          ///< The last round was held back
    int64_t held_key_ = 0;       ///< Oldest key held back
    /// Keys of the windows of the rings
    alignas(kCacheLine) std::array<int64_t, kMaxRings * kWindow> keys_{};
  };

  /// Event queue of the sinks.
  template <typename T, typename Order>
  using EventQueue = std::conditional_t<SORALOG_RING_PER_THREAD,
                                        PerThreadRings<T, Order>,
                                        SharedRing<T>>;

}  // namespace soralog

#undef SORALOG_NOINLINE
