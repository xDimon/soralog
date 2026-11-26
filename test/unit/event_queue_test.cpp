/**
 * Copyright Soramitsu Co., 2021-2023
 * Copyright Quadrivium Co., 2023
 * All Rights Reserved
 * SPDX-License-Identifier: Apache-2.0
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <deque>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <new>
#include <thread>
#include <vector>

#include "soralog/event_queue.hpp"

using namespace soralog;
using namespace std::chrono_literals;

namespace {

  /// Element of the tests: the key is given explicitly, or taken from the
  /// shared counter when the element is built, as an event takes its time
  struct Item {
    Item(int64_t key, size_t producer, size_t seq)
        : key(key), producer(producer), seq(seq) {}
    int64_t key;
    size_t producer;
    size_t seq;
  };

  /// Keys of items and a clock set by the test.
  struct ManualOrder {
    inline static std::atomic<int64_t> clock{0};

    static int64_t key(const Item &item) noexcept {
      return item.key;
    }
    static int64_t now() noexcept {
      return clock.load();
    }
    static constexpr int64_t span(std::chrono::microseconds time) noexcept {
      return time.count();
    }
    static constexpr std::chrono::nanoseconds time(int64_t span) noexcept {
      return std::chrono::microseconds(span);
    }
  };

  using Queue = PerThreadRings<Item, ManualOrder>;

  /// A next key for an item being built now.
  int64_t tick() {
    static std::atomic<int64_t> counter{0};
    return ++counter;
  }

  /// Takes everything get() lets out.
  std::vector<Item> drain(Queue &queue) {
    std::vector<Item> items;
    while (auto ref = queue.get()) {
      items.push_back(*ref);
    }
    return items;
  }

  /// Puts an item into the ring of the calling thread, waiting for room.
  void put(Queue &queue, int64_t key, size_t producer, size_t seq) {
    while (not queue.ring().put(key, producer, seq)) {
      std::this_thread::yield();
    }
  }

  /// Checks that every producer's items go in the order they were put and
  /// none is missing.
  void expectOrderOfProducers(const std::vector<Item> &items,
                              size_t producers,
                              size_t per_producer) {
    std::vector<size_t> next(producers, 0);
    for (const auto &item : items) {
      ASSERT_LT(item.producer, producers);
      EXPECT_EQ(item.seq, next[item.producer]) << "producer " << item.producer;
      next[item.producer] = item.seq + 1;
    }
    for (size_t p = 0; p < producers; ++p) {
      EXPECT_EQ(next[p], per_producer) << "producer " << p;
    }
  }

  /// Lets threads go on together once all of them have come.
  class Barrier {
   public:
    explicit Barrier(size_t count) : left_(count) {}

    void arriveAndWait() {
      std::unique_lock lock(mutex_);
      if (--left_ == 0) {
        condvar_.notify_all();
      } else {
        condvar_.wait(lock, [this] { return left_ == 0; });
      }
    }

   private:
    std::mutex mutex_;
    std::condition_variable condvar_;
    size_t left_;
  };

  /// Keys of items and a clock set by the test, as ManualOrder, and a hook
  /// called when the consumer reads a key.
  struct HookedOrder {
    inline static std::atomic<int64_t> clock{0};
    /// Called with every item whose key is read; until it returns true
    inline static std::function<bool(const Item &)> hook;

    static int64_t key(const Item &item) noexcept {
      if (hook and hook(item)) {
        hook = nullptr;
      }
      return item.key;
    }
    static int64_t now() noexcept {
      return clock.load();
    }
    static constexpr int64_t span(std::chrono::microseconds time) noexcept {
      return time.count();
    }
    static constexpr std::chrono::nanoseconds time(int64_t span) noexcept {
      return std::chrono::microseconds(span);
    }
  };

  using HookedQueue = PerThreadRings<Item, HookedOrder>;

  /// Takes everything get() lets out, appending to the items taken before.
  void drainInto(HookedQueue &queue, std::vector<Item> &items) {
    while (auto ref = queue.get()) {
      items.push_back(*ref);
    }
  }

  /// Keys of the items, in their order.
  std::vector<int64_t> keysOf(const std::vector<Item> &items) {
    std::vector<int64_t> keys;
    keys.reserve(items.size());
    for (const auto &item : items) {
      keys.push_back(item.key);
    }
    return keys;
  }

  /// A thread running the tasks given to it in turn: it keeps its rings
  /// between the tasks.
  class TaskThread {
   public:
    TaskThread() : thread_([this] { loop(); }) {}
    TaskThread(TaskThread &&) noexcept = delete;
    TaskThread(const TaskThread &) = delete;
    TaskThread &operator=(TaskThread &&) noexcept = delete;
    TaskThread &operator=(const TaskThread &) = delete;

    ~TaskThread() {
      {
        std::scoped_lock lock(mutex_);
        stop_ = true;
      }
      condvar_.notify_one();
      thread_.join();
    }

    /// Runs the task in the thread; the future is ready when it is done.
    std::future<void> start(std::function<void()> task) {
      std::packaged_task<void()> packaged(std::move(task));
      auto done = packaged.get_future();
      {
        std::scoped_lock lock(mutex_);
        tasks_.push_back(std::move(packaged));
      }
      condvar_.notify_one();
      return done;
    }

    /// Runs the task in the thread and waits for it.
    void run(std::function<void()> task) {
      start(std::move(task)).get();
    }

   private:
    void loop() {
      while (true) {
        std::packaged_task<void()> task;
        {
          std::unique_lock lock(mutex_);
          condvar_.wait(lock, [this] { return stop_ or not tasks_.empty(); });
          if (tasks_.empty()) {
            return;
          }
          task = std::move(tasks_.front());
          tasks_.pop_front();
        }
        task();
      }
    }

    std::mutex mutex_;
    std::condition_variable condvar_;
    std::deque<std::packaged_task<void()>> tasks_;
    bool stop_ = false;
    std::thread thread_;
  };

#ifndef _WIN32
  /// While set, allocations aligned beyond the default fail: so do those of
  /// rings, which are aligned to cache lines
  std::atomic_bool fail_aligned_new = false;

  /// Makes aligned allocations fail while it lives.
  struct FailAlignedNew {
    FailAlignedNew() {
      fail_aligned_new = true;
    }
    FailAlignedNew(FailAlignedNew &&) noexcept = delete;
    FailAlignedNew(const FailAlignedNew &) = delete;
    FailAlignedNew &operator=(FailAlignedNew &&) noexcept = delete;
    FailAlignedNew &operator=(const FailAlignedNew &) = delete;
    ~FailAlignedNew() {
      fail_aligned_new = false;
    }
  };
#endif

}  // namespace

#ifndef _WIN32
// Aligned allocation replaced to fail on request, see fail_aligned_new

void *operator new(std::size_t size, std::align_val_t alignment) {
  if (fail_aligned_new.load()) {
    throw std::bad_alloc();
  }
  void *ptr = nullptr;
  if (posix_memalign(&ptr,
                     std::max(static_cast<size_t>(alignment), sizeof(void *)),
                     size == 0 ? 1 : size)
      != 0) {
    throw std::bad_alloc();
  }
  return ptr;
}

void operator delete(void *ptr, std::align_val_t /*alignment*/) noexcept {
  // NOLINTNEXTLINE(cppcoreguidelines-no-malloc,hicpp-no-malloc)
  std::free(ptr);
}

void operator delete(void *ptr,
                     std::size_t /*size*/,
                     std::align_val_t /*alignment*/) noexcept {
  // NOLINTNEXTLINE(cppcoreguidelines-no-malloc,hicpp-no-malloc)
  std::free(ptr);
}
#endif

/**
 * @given A queue and one producer.
 * @when The producer puts more items than a ring holds, the consumer takes
 *       them meanwhile.
 * @then The items go out in the order they were put.
 */
TEST(PerThreadRingsTest, OneThreadKeepsOrder) {
  Queue queue(16, 0);
  std::vector<Item> items;
  for (size_t seq = 0; seq < 1000; ++seq) {
    // Equal keys, as of events within one microsecond
    if (not queue.ring().put(static_cast<int64_t>(seq / 10), 0, seq)) {
      auto taken = drain(queue);
      items.insert(items.end(), taken.begin(), taken.end());
      ASSERT_TRUE(queue.ring().put(static_cast<int64_t>(seq / 10), 0, seq));
    }
  }
  auto taken = drain(queue);
  items.insert(items.end(), taken.begin(), taken.end());

  expectOrderOfProducers(items, 1, 1000);
  EXPECT_EQ(queue.rings(), 1u);
  EXPECT_EQ(queue.size(), 0u);
}

/**
 * @given A queue and producers putting items with keys that interleave.
 * @when The consumer takes everything they have put.
 * @then Items go out in the order of keys, and every producer's in the
 *       order they were put.
 */
TEST(PerThreadRingsTest, MergesByKey) {
  constexpr size_t kProducers = 4;
  constexpr size_t kItems = 1000;
  Queue queue(kItems, 0);
  // All producers have their rings before any exits and leaves its ring
  Barrier started(kProducers);
  std::vector<std::thread> threads;
  for (size_t p = 0; p < kProducers; ++p) {
    threads.emplace_back([&queue, &started, p] {
      for (size_t seq = 0; seq < kItems; ++seq) {
        put(queue, static_cast<int64_t>(seq * kProducers + p), p, seq);
        if (seq == 0) {
          started.arriveAndWait();
        }
      }
    });
  }
  for (auto &thread : threads) {
    thread.join();
  }

  const auto items = drain(queue);
  ASSERT_EQ(items.size(), kProducers * kItems);
  for (size_t i = 0; i < items.size(); ++i) {
    EXPECT_EQ(items[i].key, static_cast<int64_t>(i));
  }
  expectOrderOfProducers(items, kProducers, kItems);
  EXPECT_EQ(queue.rings(), kProducers);
}

/**
 * @given Producers putting items with keys taken when the items are built,
 *       into rings smaller than they put.
 * @when The consumer takes items while they are being put.
 * @then Every producer's items go in the order they were put, none missing.
 */
TEST(PerThreadRingsTest, MergesWhileProducing) {
  constexpr size_t kProducers = 4;
  constexpr size_t kItems = 20000;
  Queue queue(64, 0);
  std::atomic_bool done = false;
  std::vector<Item> items;
  std::thread consumer([&] {
    queue.hold_back(true);
    while (true) {
      ManualOrder::clock = tick();
      const bool last = done.load();
      auto taken = drain(queue);
      items.insert(items.end(), taken.begin(), taken.end());
      if (last and taken.empty() and queue.size() == 0) {
        break;
      }
    }
  });
  std::vector<std::thread> threads;
  for (size_t p = 0; p < kProducers; ++p) {
    threads.emplace_back([&queue, p] {
      for (size_t seq = 0; seq < kItems; ++seq) {
        auto &ring = queue.ring();
        while (not ring.put(tick(), p, seq)) {
          std::this_thread::yield();
        }
      }
    });
  }
  for (auto &thread : threads) {
    thread.join();
  }
  done = true;
  consumer.join();

  ASSERT_EQ(items.size(), kProducers * kItems);
  expectOrderOfProducers(items, kProducers, kItems);
}

/**
 * @given A producer that has put items and exited, its ring not drained.
 * @when Another producer puts items after it.
 * @then It takes the same ring, and the items of the first go out first.
 */
TEST(PerThreadRingsTest, RingOfExitedThreadIsReused) {
  Queue queue(16, 0);
  std::thread([&] {
    for (size_t seq = 0; seq < 5; ++seq) {
      put(queue, static_cast<int64_t>(seq), 0, seq);
    }
  }).join();
  std::thread([&] {
    for (size_t seq = 0; seq < 5; ++seq) {
      put(queue, static_cast<int64_t>(5 + seq), 1, seq);
    }
  }).join();

  EXPECT_EQ(queue.rings(), 1u);
  const auto items = drain(queue);
  ASSERT_EQ(items.size(), 10u);
  for (size_t i = 0; i < items.size(); ++i) {
    EXPECT_EQ(items[i].producer, i < 5 ? 0u : 1u);
  }
  expectOrderOfProducers(items, 2, 5);
}

/**
 * @given More producers alive at once than a queue has rings.
 * @when All of them put items.
 * @then They share the rings, and every producer's items go in the order
 *       they were put.
 */
TEST(PerThreadRingsTest, MoreThreadsThanRings) {
  constexpr size_t kProducers = 2 * Queue::kMaxRings + 1;
  constexpr size_t kItems = 500;
  Queue queue(64, 0);
  Barrier started(kProducers + 1);
  std::atomic_bool done = false;
  std::vector<Item> items;
  std::vector<std::thread> threads;
  for (size_t p = 0; p < kProducers; ++p) {
    threads.emplace_back([&, p] {
      put(queue, tick(), p, 0);  // Every producer takes a ring first
      started.arriveAndWait();
      for (size_t seq = 1; seq < kItems; ++seq) {
        put(queue, tick(), p, seq);
      }
    });
  }
  started.arriveAndWait();
  EXPECT_EQ(queue.rings(), Queue::kMaxRings);
  std::thread consumer([&] {
    while (true) {
      const bool last = done.load();
      auto taken = drain(queue);
      items.insert(items.end(), taken.begin(), taken.end());
      if (last and taken.empty() and queue.size() == 0) {
        break;
      }
    }
  });
  for (auto &thread : threads) {
    thread.join();
  }
  done = true;
  consumer.join();

  ASSERT_EQ(items.size(), kProducers * kItems);
  expectOrderOfProducers(items, kProducers, kItems);
}

/**
 * @given A producer that has claimed a position and not published it, and
 *       another one that has published a newer item.
 * @when The consumer takes items with and without holding back.
 * @then Holding back, it keeps the item until the grace after its key has
 *       passed and tells how long that is; otherwise it lets the item out.
 */
TEST(PerThreadRingsTest, HoldsBackForClaimedPosition) {
  Queue queue(16, 0);
  std::mutex mutex;
  std::condition_variable condvar;
  bool claimed = false;
  bool publish = false;
  // Claims a position with key 95 and publishes it when told
  std::thread slow([&] {
    auto node = queue.ring().put(95, 1, 0);
    ASSERT_TRUE(node);
    std::unique_lock lock(mutex);
    claimed = true;
    condvar.notify_all();
    condvar.wait(lock, [&] { return publish; });
  });
  {
    std::unique_lock lock(mutex);
    condvar.wait(lock, [&] { return claimed; });
  }
  std::thread([&] { put(queue, 100, 0, 0); }).join();

  queue.hold_back(true);
  ManualOrder::clock = 110;  // The item is newer than the grace before now
  EXPECT_FALSE(queue.get());
  EXPECT_EQ(queue.hold_time(), 10us);

  queue.hold_back(false);
  {
    auto ref = queue.get();
    ASSERT_TRUE(ref);
    EXPECT_EQ(ref->key, 100);
  }
  EXPECT_FALSE(queue.get());
  EXPECT_EQ(queue.hold_time(), 0us);

  // Another item, newer than the grace before now: held, until time passes
  std::thread([&] { put(queue, 105, 0, 1); }).join();
  queue.hold_back(true);
  EXPECT_FALSE(queue.get());
  EXPECT_EQ(queue.hold_time(), 15us);
  ManualOrder::clock = 130;
  {
    auto ref = queue.get();
    ASSERT_TRUE(ref);
    EXPECT_EQ(ref->key, 105);
  }

  {
    std::scoped_lock lock(mutex);
    publish = true;
    condvar.notify_all();
  }
  slow.join();
  {
    auto ref = queue.get();
    ASSERT_TRUE(ref);
    EXPECT_EQ(ref->key, 95);
  }
  EXPECT_FALSE(queue.get());
  EXPECT_EQ(queue.hold_time(), 0us);
}

/**
 * @given Producers that have published items, one producer idle.
 * @when The consumer takes items holding back.
 * @then Nothing is held back for a ring with nothing claimed.
 */
TEST(PerThreadRingsTest, IdleRingHoldsNothing) {
  Queue queue(16, 0);
  std::thread([&] { put(queue, 1, 0, 0); }).join();
  Barrier put_done(2);
  Barrier finish(2);
  std::thread idle([&] {
    put(queue, 2, 1, 0);
    put_done.arriveAndWait();
    finish.arriveAndWait();
  });
  put_done.arriveAndWait();
  EXPECT_EQ(drain(queue).size(), 2u);

  // The idle producer keeps its ring and puts nothing
  std::thread([&] { put(queue, 50, 0, 1); }).join();
  queue.hold_back(true);
  ManualOrder::clock = 50;
  auto ref = queue.get();
  ASSERT_TRUE(ref);
  EXPECT_EQ(ref->key, 50);

  finish.arriveAndWait();
  idle.join();
}

/**
 * @given A thread that has put items into a queue destroyed since.
 * @when The thread puts items into another queue and exits.
 * @then Nothing breaks, and the ring it has used is free for others.
 */
TEST(PerThreadRingsTest, QueueDestroyedBeforeThread) {
  auto first = std::make_unique<Queue>(16, 0);
  Queue *second = nullptr;
  std::mutex mutex;
  std::condition_variable condvar;
  int step = 0;
  auto wait_for = [&](int value) {
    std::unique_lock lock(mutex);
    condvar.wait(lock, [&] { return step >= value; });
  };
  auto go = [&](int value) {
    std::scoped_lock lock(mutex);
    step = value;
    condvar.notify_all();
  };
  std::thread thread([&] {
    put(*first, 1, 0, 0);
    go(1);
    wait_for(2);
    put(*second, 2, 0, 0);
  });
  wait_for(1);
  EXPECT_EQ(drain(*first).size(), 1u);
  first.reset();
  // Likely at the address of the first one
  auto other = std::make_unique<Queue>(16, 0);
  second = other.get();
  go(2);
  thread.join();

  std::thread([&] { put(*second, 3, 1, 0); }).join();
  EXPECT_EQ(second->rings(), 1u);
  const auto items = drain(*second);
  ASSERT_EQ(items.size(), 2u);
  EXPECT_EQ(items[0].key, 2);
  EXPECT_EQ(items[1].key, 3);
}

/**
 * @given A thread putting into more queues than fit into its cache.
 * @when It exits.
 * @then Every queue has got its items, and the rings are free for others.
 */
TEST(PerThreadRingsTest, ManyQueuesPerThread) {
  constexpr size_t kQueues = 40;
  std::vector<std::unique_ptr<Queue>> queues;
  for (size_t q = 0; q < kQueues; ++q) {
    queues.push_back(std::make_unique<Queue>(16, 0));
  }
  std::thread([&] {
    for (size_t seq = 0; seq < 3; ++seq) {
      for (size_t q = 0; q < kQueues; ++q) {
        put(*queues[q], static_cast<int64_t>(seq), q, seq);
      }
    }
  }).join();
  std::thread([&] {
    for (size_t q = 0; q < kQueues; ++q) {
      put(*queues[q], 3, q, 3);
    }
  }).join();

  for (size_t q = 0; q < kQueues; ++q) {
    EXPECT_EQ(queues[q]->rings(), 1u) << "queue " << q;
    const auto items = drain(*queues[q]);
    ASSERT_EQ(items.size(), 4u) << "queue " << q;
    for (size_t i = 0; i < items.size(); ++i) {
      EXPECT_EQ(items[i].producer, q);
      EXPECT_EQ(items[i].seq, i);
    }
  }
}

/**
 * @given A queue whose consumer stops taking items in the middle of a round.
 * @when It releases what it has taken.
 * @then The slots are free for producers, the rest goes out later in order.
 */
TEST(PerThreadRingsTest, ReleaseInTheMiddle) {
  Queue queue(4, 0);
  std::thread([&] {
    for (size_t seq = 0; seq < 4; ++seq) {
      put(queue, static_cast<int64_t>(seq), 0, seq);
    }
    {
      auto first = queue.get();
      ASSERT_TRUE(first);
      EXPECT_EQ(first->seq, 0u);
    }
    {
      auto second = queue.get();
      ASSERT_TRUE(second);
      EXPECT_EQ(second->seq, 1u);
    }
    EXPECT_FALSE(queue.ring().put(4, 0, 4));  // Taken, not released
    queue.release();
    EXPECT_EQ(queue.size(), 2u);
    put(queue, 4, 0, 4);
    put(queue, 5, 0, 5);
  }).join();
  const auto items = drain(queue);
  ASSERT_EQ(items.size(), 4u);
  for (size_t i = 0; i < items.size(); ++i) {
    EXPECT_EQ(items[i].seq, i + 2);
  }
}

/**
 * @given A ring with an event newer than those after it, as of a thread of
 *       a shared ring suspended before taking the key, and another ring.
 * @when The consumer takes the items.
 * @then The ring goes out in its order, the events after the newer one are
 *       not held back behind it.
 */
TEST(PerThreadRingsTest, EventOutOfOrderInRing) {
  Queue queue(16, 0);
  Barrier started(2);
  Barrier finish(2);
  std::thread other([&] {
    put(queue, 2, 1, 0);
    started.arriveAndWait();
    finish.arriveAndWait();
    put(queue, 6, 1, 1);
  });
  started.arriveAndWait();
  put(queue, 1000, 0, 0);
  put(queue, 3, 0, 1);
  put(queue, 4, 0, 2);
  finish.arriveAndWait();
  other.join();

  const auto items = drain(queue);
  ASSERT_EQ(items.size(), 5u);
  std::vector<int64_t> keys;
  for (const auto &item : items) {
    keys.push_back(item.key);
  }
  EXPECT_EQ(keys, (std::vector<int64_t>{2, 1000, 3, 4, 6}));
}

/**
 * @given A queue nobody has put into yet.
 * @when Its rings are counted.
 * @then It has one ring: the memory is taken with the queue.
 */
TEST(PerThreadRingsTest, FirstRingComesWithQueue) {
  Queue queue(16, 0);
  EXPECT_EQ(queue.rings(), 1u);
  std::thread([&] { put(queue, 1, 0, 0); }).join();
  EXPECT_EQ(queue.rings(), 1u);
  EXPECT_EQ(drain(queue).size(), 1u);
}

#ifndef _WIN32
/**
 * @given A queue whose ring is used by a producer alive.
 * @when Another producer puts while no memory for a new ring is available.
 * @then It shares the existing ring, nothing is thrown, and the items go
 *       out in the order of keys.
 */
TEST(PerThreadRingsTest, SharesRingWithoutMemoryForNewOne) {
  Queue queue(16, 0);
  TaskThread first;
  TaskThread second;
  first.run([&] { put(queue, 1, 0, 0); });
  {
    FailAlignedNew failing;
    second.run([&] { put(queue, 2, 1, 0); });
  }
  first.run([&] { put(queue, 3, 0, 1); });
  second.run([&] { put(queue, 4, 1, 1); });

  EXPECT_EQ(queue.rings(), 1u);
  const auto items = drain(queue);
  ASSERT_EQ(items.size(), 4u);
  for (size_t i = 0; i < items.size(); ++i) {
    EXPECT_EQ(items[i].key, static_cast<int64_t>(i + 1));
  }
  expectOrderOfProducers(items, 2, 2);
}
#endif

/**
 * @given Two rings, the consumer reading the window of the second one.
 * @when Meanwhile the producer of the first one, whose ring the consumer
 *       has looked at, claims a position with an older key, and the second
 *       ring gets a newer item.
 * @then Holding back, the consumer keeps the newer item for the claimed
 *       one, and the items go out in the order of keys.
 */
TEST(PerThreadRingsTest, ClaimWhileRingsAreLookedAt) {
  HookedQueue queue(16, 0);
  TaskThread first;
  TaskThread second;
  first.run([&] { ASSERT_TRUE(queue.ring().put(1, 0, 0)); });   // Ring 0
  second.run([&] { ASSERT_TRUE(queue.ring().put(2, 1, 0)); });  // Ring 1
  std::vector<Item> items;
  drainInto(queue, items);
  ASSERT_EQ(items.size(), 2u);
  ASSERT_EQ(queue.rings(), 2u);
  items.clear();

  second.run([&] { ASSERT_TRUE(queue.ring().put(3, 1, 1)); });
  std::promise<void> claimed;
  std::promise<void> publish;
  auto published = publish.get_future().share();
  std::future<void> claimed_done;
  HookedOrder::hook = [&](const Item &item) {
    if (item.producer != 1 or item.seq != 1) {
      return false;
    }
    // The consumer has looked at ring 0 already
    claimed_done = first.start([&] {
      auto node = queue.ring().put(4, 0, 1);  // Published when the task ends
      EXPECT_TRUE(node);
      claimed.set_value();
      published.wait();
    });
    claimed.get_future().wait();
    second.run([&] { ASSERT_TRUE(queue.ring().put(5, 1, 2)); });
    return true;
  };
  queue.hold_back(true);
  HookedOrder::clock = 24;  // The grace before now ends at key 4
  drainInto(queue, items);
  const bool hooked = not HookedOrder::hook;
  HookedOrder::hook = nullptr;
  const auto let_out = keysOf(items);
  const auto held = queue.hold_time();
  // Published whatever has gone out, not to leave the producer waiting
  publish.set_value();
  if (claimed_done.valid()) {
    claimed_done.get();
  }
  drainInto(queue, items);

  EXPECT_TRUE(hooked);
  EXPECT_EQ(let_out, (std::vector<int64_t>{3}));
  EXPECT_EQ(held, 1us);
  EXPECT_EQ(keysOf(items), (std::vector<int64_t>{3, 4, 5}));
}

/**
 * @given A ring, the consumer reading its window.
 * @when Meanwhile another producer adds a ring and claims a position in it
 *       with an older key, and the first ring gets a newer item.
 * @then Holding back, the consumer keeps the newer item for the claimed
 *       one, and the items go out in the order of keys.
 */
TEST(PerThreadRingsTest, RingAddedWhileRingsAreLookedAt) {
  HookedQueue queue(16, 0);
  TaskThread first;
  TaskThread second;
  first.run([&] { ASSERT_TRUE(queue.ring().put(1, 0, 0)); });
  std::promise<void> claimed;
  std::promise<void> publish;
  auto published = publish.get_future().share();
  std::future<void> claimed_done;
  HookedOrder::hook = [&](const Item &item) {
    if (item.producer != 0 or item.seq != 0) {
      return false;
    }
    claimed_done = second.start([&] {
      auto node = queue.ring().put(2, 1, 0);  // In a new ring
      EXPECT_TRUE(node);
      claimed.set_value();
      published.wait();
    });
    claimed.get_future().wait();
    first.run([&] { ASSERT_TRUE(queue.ring().put(3, 0, 1)); });
    return true;
  };
  queue.hold_back(true);
  HookedOrder::clock = 22;  // The grace before now ends at key 2
  std::vector<Item> items;
  drainInto(queue, items);
  const bool hooked = not HookedOrder::hook;
  HookedOrder::hook = nullptr;
  const auto let_out = keysOf(items);
  // Published whatever has gone out, not to leave the producer waiting
  publish.set_value();
  if (claimed_done.valid()) {
    claimed_done.get();
  }
  drainInto(queue, items);

  EXPECT_TRUE(hooked);
  EXPECT_EQ(let_out, (std::vector<int64_t>{1}));
  EXPECT_EQ(queue.rings(), 2u);
  EXPECT_EQ(keysOf(items), (std::vector<int64_t>{1, 2, 3}));
}

/**
 * @given A thread taking rings of new queues, and threads leaving rings at
 *       exit: both look through the queues alive.
 * @when Queues are created and destroyed meanwhile, often at the addresses
 *       of destroyed ones.
 * @then Every queue gets the items put into it; a queue is listed only once
 *       it is complete (seen by a thread sanitizer).
 */
TEST(PerThreadRingsTest, QueuesCreatedWhileThreadsLookThemUp) {
  constexpr size_t kExits = 200;
  Queue queue(16, 0);
  std::atomic_bool stop = false;
  std::thread taker([&] {
    put(queue, 0, 0, 0);
    while (not stop.load()) {
      // Remembering the ring looks up the queues of the previous rounds
      Queue other(1, 0);
      put(other, 1, 0, 0);
      EXPECT_EQ(drain(other).size(), 1u);
    }
  });
  for (size_t n = 0; n < kExits; ++n) {
    {
      Queue other(1, 0);
    }
    std::thread([&] { put(queue, 0, 1, n); }).join();
    drain(queue);
  }
  stop = true;
  taker.join();
}
