/**
 * Copyright Soramitsu Co., 2021-2023
 * Copyright Quadrivium Co., 2023
 * All Rights Reserved
 * SPDX-License-Identifier: Apache-2.0
 */

#include <soralog/event_queue.hpp>

#include <algorithm>
#include <atomic>
#include <mutex>
#include <new>
#include <vector>

namespace soralog::detail {

  namespace {

    /// A ring a thread uses: the queue, the index of the ring in it, the ring.
    struct Entry {
      const RingDirectory *queue;  ///< Address of the queue
      uint64_t id;                 ///< Number of the queue; zero if unused
      size_t index;
      void *ring;

      /// Whether the entry is of the given queue.
      bool of(const RingDirectory *directory, uint64_t number) const noexcept {
        return queue == directory and id == number;
      }
    };

    /// Entries looked through by the producer when it puts into a queue other
    /// than the one it put into last; enough for the sinks a thread usually
    /// logs into
    constexpr size_t kCachedRings = 16;

    /// Rings of the calling thread. Has no constructor or destructor, so
    /// accessing it costs no check of initialization; used entries come first
    // NOLINTNEXTLINE(*-avoid-c-arrays,*-avoid-non-const-global-variables)
    thread_local Entry cache[kCachedRings];

    /// Queues alive, under a mutex: a thread leaving its rings at exit
    /// checks that their queue still exists
    struct Registry {
      std::mutex mutex;
      std::vector<RingDirectory *> queues;
      /// Taken without the mutex: a queue gets its number before it is listed
      std::atomic<uint64_t> last_id = 0;

      /// The queue of an entry if it is alive, otherwise nullptr.
      RingDirectory *find(const Entry &entry) const noexcept {
        auto it = std::ranges::find(queues, entry.queue);
        return it == queues.end() or (*it)->id() != entry.id ? nullptr : *it;
      }
    };

    /// Never destroyed: threads may exit after static objects are destroyed
    Registry &registry() {
      // NOLINTNEXTLINE(cppcoreguidelines-owning-memory)
      static auto *const instance = new Registry();
      return *instance;
    }

    /// Set when the calling thread has left its rings: logging from the
    /// destructors of thread-local objects goes on in the rings remembered
    // NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
    thread_local bool exited = false;

    /**
     * Rings beyond the cache, and leaving the rings when the thread exits.
     * Created at the first ring the thread takes.
     */
    struct ThreadRings {
      std::vector<Entry> more;

      ThreadRings() = default;
      ThreadRings(ThreadRings &&) noexcept = delete;
      ThreadRings(const ThreadRings &) = delete;
      ThreadRings &operator=(ThreadRings &&) noexcept = delete;
      ThreadRings &operator=(const ThreadRings &) = delete;

      ~ThreadRings() {
        auto &reg = registry();
        std::scoped_lock lock(reg.mutex);
        auto leave = [&reg](const Entry &entry) {
          if (entry.id == 0) {
            return;
          }
          if (auto *queue = reg.find(entry)) {
            queue->leave(entry.index);
          }
        };
        std::ranges::for_each(cache, leave);
        std::ranges::for_each(more, leave);
        exited = true;
      }
    };

    // NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
    thread_local ThreadRings thread_rings;

  }  // namespace

  RingDirectory::RingDirectory()
      : id_(registry().last_id.fetch_add(1, std::memory_order_relaxed) + 1) {
    // Listed only when complete: threads look through the list for theirs
    auto &reg = registry();
    std::scoped_lock lock(reg.mutex);
    reg.queues.push_back(this);
  }

  RingDirectory::~RingDirectory() {
    auto &reg = registry();
    std::scoped_lock lock(reg.mutex);
    reg.queues.erase(std::ranges::find(reg.queues, this));
  }

  void *RingDirectory::find() const noexcept {
    for (const auto &entry : cache) {
      if (entry.of(this, id_)) {
        return entry.ring;
      }
      if (entry.id == 0) {
        break;
      }
    }
    return nullptr;
  }

  void *RingDirectory::findMore() const noexcept {
    if (exited) {
      return nullptr;
    }
    for (const auto &entry : thread_rings.more) {
      if (entry.of(this, id_)) {
        return entry.ring;
      }
    }
    return nullptr;
  }

  void RingDirectory::remember(size_t index, void *ring) noexcept {
    auto &reg = registry();
    std::scoped_lock lock(reg.mutex);
    const Entry entry{.queue = this, .id = id_, .index = index, .ring = ring};
    // An entry of a destroyed queue is free: the thread has nothing to leave
    // there. Entries of live queues are never replaced: the thread would take
    // another ring of the queue next time, and its events in two rings could
    // go out of order
    auto reusable = [&reg](const Entry &cached) {
      return cached.id == 0 or reg.find(cached) == nullptr;
    };
    auto it = std::ranges::find_if(cache, reusable);
    if (it != std::end(cache)) {
      *it = entry;
    }
    if (exited) {
      // Logging from destructors of thread-local objects: a ring not
      // remembered is taken anew by every call, maybe another ring of the
      // queue, so these late events of the thread may go out of order, and
      // every ring taken so keeps the thread counted among its users
      return;
    }
    // From the first ring on, the thread leaves its rings at exit
    auto &more = thread_rings.more;
    if (it != std::end(cache)) {
      return;
    }
    if (auto jt = std::ranges::find_if(more, reusable); jt != more.end()) {
      *jt = entry;
    } else {
      try {
        more.push_back(entry);
      } catch (const std::bad_alloc &) {
        // Not remembered: the ring is taken anew next time, which only
        // counts the thread among its users once more
      }
    }
  }

}  // namespace soralog::detail
