/**
 * Copyright Soramitsu Co., 2021-2023
 * Copyright Quadrivium Co., 2023
 * All Rights Reserved
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <algorithm>
#include <atomic>
#include <cassert>
#include <cstddef>
#include <memory>
#include <new>
#include <stdexcept>
#include <type_traits>
#include <utility>

#ifdef NDEBUG
#define IF_RELEASE true
#else
#define IF_RELEASE false
#endif

/**
 * @brief Implements a circular buffer for log events without locks.
 *
 * This buffer is used for efficient, thread-safe logging. It provides
 * FIFO storage and retrieval of events using atomic operations only; see
 * CircularBuffer for its progress guarantees.
 */

namespace soralog {

  namespace detail {

    /// Data written by different threads is kept apart by this distance to
    /// avoid false sharing. GCC warns that the value depends on -mtune (and
    /// so does the layout of the classes using it); the warning is silenced
    /// deliberately.
#ifdef __cpp_lib_hardware_interference_size
#if defined(__GNUC__) and not defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winterference-size"
#endif
    inline constexpr size_t kCacheLine =
        std::hardware_destructive_interference_size;
#if defined(__GNUC__) and not defined(__clang__)
#pragma GCC diagnostic pop
#endif
#else
    // Covers adjacent-line prefetch on x86 and the line of Apple silicon
    inline constexpr size_t kCacheLine = 128;
#endif

  }  // namespace detail

  /**
   * @class CircularBuffer
   * @brief A bounded multi-producer queue with fixed capacity and in-place
   * elements, consumed by one thread at a time.
   *
   * Implements the bounded queue of Dmitry Vyukov. Every slot carries a
   * sequence number telling whose turn it is; with `pos` being a position
   * in the infinite stream of elements and the slot being `pos % capacity`:
   *  - `2 * pos`                    — the slot is free for the producer of
   *                                   position `pos`;
   *  - `2 * pos + 1`                — the slot holds the published element of
   *                                   position `pos`, ready for a consumer;
   *  - `2 * (pos + capacity)`       — a consumer has released the slot, it is
   *                                   free for the producer of the next lap.
   * Doubling keeps "published" (odd) apart from "free" (even) even for
   * capacity 1, where the original scheme is ambiguous.
   *
   * A producer claims a position by CAS on the shared counter, so the only
   * contended operation is one CAS per element. Consumers take turns (see
   * get()), so the consumer advances its counter by a plain store. The
   * element is built right in the slot and published when the returned
   * NodeRef is destroyed; the consumer reads it in place and releases the
   * slot the same way.
   *
   * Not lock-free in the strict sense: a producer suspended between claiming
   * a position and publishing it holds back consumption of the elements after
   * it. Nothing is lost - get() returns nothing until the element is
   * published (see has_ready()).
   *
   * Capacity must be positive; it is checked once, in the constructor.
   *
   * Elements are never destroyed explicitly, so T must be trivially
   * destructible.
   *
   * @tparam T Type of elements stored in the buffer.
   */
  template <typename T>
  class CircularBuffer final {
    static_assert(std::is_trivially_destructible_v<T>,
                  "Elements of CircularBuffer are never destroyed explicitly");

   public:
    using element_type = T;

    /**
     * @struct Node
     * @brief Represents a buffer node storing a single element.
     */
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-member-init,hicpp-member-init)
    struct Node final {
      // item_ is raw storage: the element is constructed in place later
      // NOLINTNEXTLINE(cppcoreguidelines-pro-type-member-init,hicpp-member-init)
      explicit Node(size_t seq) noexcept : seq(seq) {}

      /**
       * @brief Initializes the node with an element.
       * @tparam Args Argument types for constructing the element.
       * @param args Arguments forwarded to the element's constructor.
       */
      template <typename... Args>
      void init(Args &&...args) {
        new (item_) T(std::forward<Args>(args)...);
      }

      /**
       * @brief Retrieves the stored element.
       * @return Reference to the element.
       */
      inline const T &item() const {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
        return *std::launder(reinterpret_cast<const T *>(item_));
      }

      // NOLINTNEXTLINE(cppcoreguidelines-non-private-member-variables-in-classes)
      std::atomic_size_t seq;  ///< Turn of the slot, see class description.

     private:
      // NOLINTNEXTLINE(cppcoreguidelines-avoid-c-arrays,hicpp-avoid-c-arrays,modernize-avoid-c-arrays)
      alignas(std::alignment_of_v<T>) char item_[sizeof(T)];
    };

    /**
     * @class NodeRef
     * @brief Ownership of a slot: publishes or releases it when destroyed.
     */
    class NodeRef {
      Node *node_ = nullptr;
      size_t seq_ = 0;  ///< Sequence number to store on destruction
      size_t pos_ = 0;  ///< Position of the element in the stream

     public:
      NodeRef() noexcept = default;
      NodeRef(NodeRef &&) noexcept = delete;
      NodeRef(const NodeRef &) = delete;
      NodeRef &operator=(NodeRef &&) noexcept = delete;
      NodeRef &operator=(const NodeRef &) = delete;

      NodeRef(Node &node, size_t seq, size_t pos) noexcept
          : node_(&node), seq_(seq), pos_(pos) {}

      /**
       * @brief Publishes (producer) or releases (consumer) the slot.
       */
      ~NodeRef() noexcept(IF_RELEASE) {
        if (node_) {
          node_->seq.store(seq_, std::memory_order_release);
        }
      }

      /**
       * @brief Accesses the stored element.
       * @return Reference to the element.
       */
      const T &operator*() const noexcept(IF_RELEASE) {
        assert(node_);
        return node_->item();
      }

      /**
       * @brief Accesses the stored element.
       * @return Pointer to the element.
       */
      const T *operator->() const noexcept(IF_RELEASE) {
        assert(node_);
        return &(node_->item());
      }

      /**
       * @brief Checks if the reference holds a valid node.
       * @return True if valid, false otherwise.
       */
      explicit operator bool() const noexcept {
        return node_ != nullptr;
      }

      /**
       * @brief Gets the position of the element in the infinite stream of
       * elements: 0 for the first element ever put, 1 for the next one, etc.
       * @return Position; 0 for an empty reference.
       */
      size_t position() const noexcept {
        return pos_;
      }
    };

    CircularBuffer() = delete;
    CircularBuffer(CircularBuffer &&) noexcept = delete;
    CircularBuffer(const CircularBuffer &) = delete;
    ~CircularBuffer() = default;
    CircularBuffer &operator=(CircularBuffer &&) noexcept = delete;
    CircularBuffer &operator=(const CircularBuffer &) = delete;

    /**
     * @brief Constructs a circular buffer.
     * @param capacity Maximum number of elements.
     * @param padding Extra space after each element (e.g. for event text).
     * @throws std::invalid_argument if capacity is zero.
     */
    CircularBuffer(size_t capacity, size_t padding)
        : capacity_(checkCapacity(capacity)),
          element_size_(roundUp(sizeof(Node) + padding, kSlotAlignment)),
          raw_data_(allocate(capacity_ * element_size_)) {
      for (size_t index = 0; index < capacity_; ++index) {
        new (slot(index)) Node(2 * index);
      }
    };

    /**
     * @brief Constructs a circular buffer with no padding.
     * @param capacity Maximum number of elements.
     * @throws std::invalid_argument if capacity is zero.
     */
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-member-init,hicpp-member-init)
    explicit CircularBuffer(size_t capacity) : CircularBuffer(capacity, 0) {};

    /**
     * @brief Gets the buffer capacity.
     * @return Maximum number of elements.
     */
    size_t capacity() const noexcept {
      return capacity_;
    }

    /**
     * @brief Gets the number of elements currently stored.
     *
     * Counts claimed positions, including elements being written by producers
     * right now. Exact when the buffer is quiescent, a snapshot otherwise.
     *
     * @return Number of elements in the buffer.
     */
    size_t size() const noexcept {
      // Head first: the tail read after it is never behind it
      const auto head = dequeue_pos_.load(std::memory_order_acquire);
      const auto tail = enqueue_pos_.load(std::memory_order_acquire);
      return std::min(tail - head, capacity_);
    }

    /**
     * @brief Gets the available space in the buffer.
     * @return Number of positions not claimed. A slot taken by get() counts
     * as free while its NodeRef is still alive, so put() may fail anyway.
     */
    size_t avail() const noexcept {
      return capacity_ - size();
    }

    /**
     * @brief Checks whether the element at head() is published.
     *
     * Unlike size() it ignores elements being written right now. Intended for
     * a consumer that is about to stop: after the last get() returned nothing
     * it tells whether something was published in the meantime.
     *
     * @return True if get() would return an element. A consumer reading in
     * place may have read that element already: it is not released yet.
     */
    bool has_ready() const noexcept {
      const auto pos = dequeue_pos_.load(std::memory_order_acquire);
      return node(pos).seq.load(std::memory_order_acquire) == 2 * pos + 1;
    }

    /**
     * @brief Adds a new element to the buffer.
     *
     * The element is published when the returned reference is destroyed.
     *
     * @tparam kPrefetch Bytes at the start of the claimed slot to request for
     * writing (see prefetch()) before the element is built in it; none by
     * default. Pays when other producers write the neighbouring slots, and
     * the lines of this one are not in the cache of the thread.
     * @tparam Args Argument types for constructing the element.
     * @param args Arguments forwarded to the element's constructor.
     * @return A reference to the created node, or an empty reference if full.
     */
    template <size_t kPrefetch = 0, typename... Args>
    [[nodiscard]] NodeRef put(Args &&...args) noexcept(IF_RELEASE) {
      auto pos = enqueue_pos_.load(std::memory_order_relaxed);
      while (true) {
        auto &slot = node(pos);
        const auto seq = slot.seq.load(std::memory_order_acquire);
        const auto diff = static_cast<std::ptrdiff_t>(seq)
                        - static_cast<std::ptrdiff_t>(2 * pos);
        if (diff == 0) {
          // Slot is free for this position: claim the position
          if (enqueue_pos_.compare_exchange_weak(
                  pos, pos + 1, std::memory_order_relaxed)) {
            if constexpr (kPrefetch > kPrefetchStep) {
              // Past the first bytes: those, with seq, have just been read
              prefetch(pos, kPrefetchStep, kPrefetch);
            }
            slot.init(std::forward<Args>(args)...);
            return NodeRef(slot, 2 * pos + 1, pos);
          }
          // Failed CAS has reloaded pos
        } else if (diff < 0) {
          // Slot still belongs to the previous lap: buffer is full
          return {};
        } else {
          // Another producer has claimed this position
          pos = enqueue_pos_.load(std::memory_order_relaxed);
        }
      }
    }

    /**
     * @brief Retrieves and removes the oldest element from the buffer.
     *
     * The slot is released when the returned reference is destroyed.
     *
     * Consumers take turns: calls must not overlap, and the caller orders
     * each call after the previous one (e.g. by a lock or by a flag set with
     * acquire and cleared with release). So the position is advanced by a
     * plain store, not claimed by CAS.
     *
     * @return A reference to the retrieved node, or empty if there is no
     * published element.
     */
    NodeRef get() noexcept(IF_RELEASE) {
      const auto pos = dequeue_pos_.load(std::memory_order_relaxed);
      auto &slot = node(pos);
      if (slot.seq.load(std::memory_order_acquire) != 2 * pos + 1) {
        // Buffer is empty, or the element is not published yet
        return {};
      }
      dequeue_pos_.store(pos + 1, std::memory_order_relaxed);
      return NodeRef(slot, 2 * (pos + capacity_), pos);
    }

    // The functions below serve a consumer that does not call get(): it
    // reads published elements in place, several at a time, and releases
    // them together, storing its position once for all of them. Like get(),
    // they are called by one consumer at a time.

    /**
     * @brief Gets the position of the oldest element not released yet.
     * @return The position; for the single consumer only.
     */
    size_t head() const noexcept {
      return dequeue_pos_.load(std::memory_order_relaxed);
    }

    /**
     * @brief Gets the position the next producer is going to claim.
     * @return The position; positions from head() up to it are claimed,
     * published or not yet.
     */
    size_t tail() const noexcept {
      return enqueue_pos_.load(std::memory_order_acquire);
    }

    /**
     * @brief Requests bytes of the slot of a position for writing.
     *
     * A hint to the cache, with no effect on the buffer: the lines of the
     * bytes are fetched for writing while the thread goes on, instead of one
     * by one at the first write into each. Bytes past the slot are left out.
     *
     * @param pos Any position.
     * @param from Offset of the first byte in the slot.
     * @param to Offset past the last byte.
     */
    void prefetch(size_t pos, size_t from, size_t to) const noexcept {
      const std::byte *data = slot(pos % capacity_);
      to = std::min(to, element_size_);
      for (auto offset = from; offset < to; offset += kPrefetchStep) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic)
        prefetchForWrite(data + offset);
      }
    }

    /**
     * @brief Checks whether the element of a position is published.
     * @param pos Position from head() to head() + capacity().
     * @return True if the element can be read by at().
     */
    bool ready(size_t pos) const noexcept {
      return node(pos).seq.load(std::memory_order_acquire) == 2 * pos + 1;
    }

    /**
     * @brief Reads a published element in place.
     * @param pos Position for which ready() has returned true.
     * @return The element; valid until the position is released.
     */
    const T &at(size_t pos) const noexcept {
      return node(pos).item();
    }

    /**
     * @brief Releases the positions from head() up to the given one: their
     * slots become free for producers.
     * @param to Position after the last one released; every position before
     * it must have been ready.
     */
    void release(size_t to) noexcept {
      for (auto pos = head(); pos < to; ++pos) {
        node(pos).seq.store(2 * (pos + capacity_), std::memory_order_release);
      }
      dequeue_pos_.store(to, std::memory_order_release);
    }

   private:
    static constexpr size_t kCacheLine = detail::kCacheLine;
    static constexpr size_t kSlotAlignment =
        std::max(kCacheLine, alignof(Node));
    /// Distance between the addresses requested by prefetch(): the shortest
    /// cache line of the processors, so that no line is skipped
    static constexpr size_t kPrefetchStep = 64;

    /// Requests the cache line of an address for writing.
    static void prefetchForWrite(const std::byte *address) noexcept {
#if defined(__x86_64__) and (defined(__GNUC__) or defined(__clang__))
      // PREFETCHW whatever the target of the build: processors without it
      // run it as a no-op in 64-bit mode, while __builtin_prefetch() of
      // such a target requests the line for reading
      asm volatile("prefetchw %0" : : "m"(*address));
#elif defined(__GNUC__) or defined(__clang__)
      __builtin_prefetch(address, 1, 3);
#else
      (void)address;
#endif
    }

    struct Deleter {
      void operator()(std::byte *ptr) const noexcept {
        ::operator delete(ptr, std::align_val_t{kSlotAlignment});
      }
    };
    // NOLINTNEXTLINE(cppcoreguidelines-avoid-c-arrays,hicpp-avoid-c-arrays,modernize-avoid-c-arrays)
    using Storage = std::unique_ptr<std::byte[], Deleter>;

    static size_t checkCapacity(size_t capacity) {
      if (capacity == 0) {
        throw std::invalid_argument(
            "Capacity of CircularBuffer must be positive");
      }
      return capacity;
    }

    static constexpr size_t roundUp(size_t value, size_t alignment) {
      return (value + alignment - 1) / alignment * alignment;
    }

    static Storage allocate(size_t size) {
      return Storage(static_cast<std::byte *>(
          ::operator new(size, std::align_val_t{kSlotAlignment})));
    }

    std::byte *slot(size_t index) const noexcept {
      // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic)
      return raw_data_.get() + element_size_ * index;
    }

    Node &node(size_t pos) const noexcept {
      // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
      return *std::launder(reinterpret_cast<Node *>(slot(pos % capacity_)));
    }

    const size_t capacity_;      ///< Maximum number of elements.
    const size_t element_size_;  ///< Size of each slot.
    Storage raw_data_;           ///< Slots storage.

    /// Next position to produce into
    alignas(kCacheLine) std::atomic_size_t enqueue_pos_ = 0;
    /// Next position to consume from
    alignas(kCacheLine) std::atomic_size_t dequeue_pos_ = 0;
  };

}  // namespace soralog
