/**
 * Copyright Soramitsu Co., 2021-2023
 * Copyright Quadrivium Co., 2023
 * All Rights Reserved
 * SPDX-License-Identifier: Apache-2.0
 */

#include <gtest/gtest.h>

#include <array>
#include <atomic>
#include <chrono>
#include <iostream>
#include <mutex>
#include <random>
#include <thread>

#if __cplusplus >= 202002L
#include <latch>
#endif

#include "soralog/circular_buffer.hpp"

using namespace soralog;
using namespace testing;
using namespace std::chrono_literals;

namespace {
  /// Random delay between operations of the multi-threaded test
  std::chrono::milliseconds randomDelay() {
    thread_local std::minstd_rand rng(std::random_device{}());
    return std::chrono::milliseconds(3 + rng() % 50);
  }
}  // namespace

/**
 * @brief Tests for CircularBuffer implementation.
 *
 * This test suite verifies the behavior of CircularBuffer, including
 * basic operations, boundary conditions, and multi-threaded scenarios.
 */

/// @brief Test fixture for CircularBuffer
class CircularBufferTest : public ::testing::Test {
 public:
  /// @brief Data structure stored in CircularBuffer.
  class Data : public std::array<char, 10> {
   public:
    explicit Data(char filler) {
      std::fill(begin(), end(), filler);
    }
    bool operator==(const Data &other) const {
      return static_cast<const std::array<char, 10> &>(*this)
          == static_cast<const std::array<char, 10> &>(other);
    }
    char c() const {
      return this->front();
    }
  };

  /// @brief One for all instantiations of print().
  inline static std::mutex print_mutex;

  /// @brief Prints a line; serialized, as some tests print from two threads.
  template <typename... Args>
  static void print(const Args &...args) {
    std::lock_guard lock(print_mutex);
    (std::cout << ... << args) << '\n';
  }
};

/**
 * @brief Test buffer creation.
 *
 * @given A newly created CircularBuffer with specified capacity.
 * @when The buffer is initialized.
 * @then The buffer should be empty and have full capacity available.
 */
TEST_F(CircularBufferTest, Create) {
  size_t capacity = 5;

  CircularBuffer<Data> testee(capacity);

  EXPECT_EQ(testee.size(), 0);
  EXPECT_EQ(testee.avail(), capacity);
  EXPECT_EQ(testee.capacity(), capacity);
}

/**
 * @brief Test creating a buffer of zero capacity.
 *
 * @given Zero capacity.
 * @when A CircularBuffer is constructed.
 * @then Construction fails with std::invalid_argument.
 */
TEST_F(CircularBufferTest, ZeroCapacity) {
  EXPECT_THROW(CircularBuffer<Data> testee(0), std::invalid_argument);
}

/**
 * @brief Test inserting elements into the buffer.
 *
 * @given An empty CircularBuffer with limited capacity.
 * @when Elements are inserted up to its capacity.
 * @then The buffer should be full, and further insertions should fail.
 */
TEST_F(CircularBufferTest, Put) {
  size_t capacity = 3;

  CircularBuffer<Data> testee(capacity);

  // Fill for full
  for (size_t i = 0; i < capacity; ++i) {
    EXPECT_EQ(testee.size(), i);
    EXPECT_EQ(testee.avail(), capacity - i);
    EXPECT_EQ(testee.capacity(), capacity);

    std::cout << "--- put #" << (i + 1) << '\n';
    auto ref = testee.put('1' + i);
    EXPECT_TRUE(ref);
  }

  // Buffer should be at full capacity
  EXPECT_EQ(testee.size(), capacity);
  EXPECT_EQ(testee.avail(), 0);
  EXPECT_EQ(testee.capacity(), capacity);

  // Attempt to overfill
  std::cout << "--- put #" << (capacity + 1) << " (overfill)" << '\n';
  auto ref = testee.put('1' + capacity);
  EXPECT_FALSE(ref);  // Should fail as buffer is full

  EXPECT_EQ(testee.size(), capacity);
  EXPECT_EQ(testee.avail(), 0);
  EXPECT_EQ(testee.capacity(), capacity);
  std::cout << '\n' << '\n';
}

/**
 * @brief Test retrieving elements from the buffer.
 *
 * @given A CircularBuffer with elements added.
 * @when Elements are retrieved.
 * @then Retrieved elements should match the order of insertion.
 */
TEST_F(CircularBufferTest, Get) {
  size_t capacity = 3;

  CircularBuffer<Data> testee(capacity);

  {  // Get when empty
    EXPECT_EQ(testee.size(), 0);
    EXPECT_EQ(testee.avail(), capacity);
    EXPECT_EQ(testee.capacity(), capacity);

    std::cout << "--- get (nothing actually)" << '\n';
    // Try getting from empty buffer
    auto ref = testee.get();
    EXPECT_FALSE(ref);  // Should return nothing
  }

  // Fill buffer to full
  for (size_t i = 0; i < capacity; ++i) {
    std::ignore = testee.put('1' + i);
  }

  // Retrieve elements and verify order
  for (size_t i = 0; i < capacity; ++i) {
    EXPECT_EQ(testee.size(), capacity - i);
    EXPECT_EQ(testee.avail(), i);
    EXPECT_EQ(testee.capacity(), capacity);

    std::cout << "--- get #" << (i + 1) << '\n';
    auto ref = testee.get();
    EXPECT_TRUE(ref);

    EXPECT_EQ(*ref, Data('1' + i));
  }

  // Buffer should be empty now
  EXPECT_EQ(testee.size(), 0);
  EXPECT_EQ(testee.avail(), capacity);
  EXPECT_EQ(testee.capacity(), capacity);
}

/**
 * @brief Test sequential put and get operations.
 *
 * @given A CircularBuffer with limited capacity.
 * @when Elements are added and removed in sequence.
 * @then The buffer should behave as expected, maintaining the correct state.
 */
TEST_F(CircularBufferTest, PutGet) {
  size_t capacity = 10;

  size_t i = 0;

  for (size_t lag = 0; lag < capacity; ++lag) {
    CircularBuffer<Data> testee(capacity);

    // Pre-fill buffer up to lag
    for (size_t n = 0; n < lag; ++n) {
      char c = '0' + (++i % capacity);
      auto ref_put = testee.put(c);
      EXPECT_TRUE(ref_put);
      std::cout << "[lag=" << lag << "]: "          //
                << "put " << ref_put->c() << " > "  //
                << "size=" << testee.size() << " avail=" << testee.avail()
                << '\n';
    }

    // Perform put/get operations in sequence
    for (auto n = 0; n < capacity; ++n) {
      {
        char c = '0' + (++i % capacity);
        auto ref_put = testee.put(c);
        EXPECT_TRUE(ref_put);
        std::cout << "[lag=" << lag << "]: "          //
                  << "put " << ref_put->c() << " > "  //
                  << "size=" << testee.size() << " avail=" << testee.avail()
                  << '\n';
      }
      {
        auto ref_get = testee.get();
        EXPECT_TRUE(ref_get);
        std::cout << "[lag=" << lag << "]: "          //
                  << "get " << ref_get->c() << " > "  //
                  << "size=" << testee.size() << " avail=" << testee.avail()
                  << '\n';
      }
    }
  }
}

/**
 * @brief Test positions reported by references.
 *
 * @given A CircularBuffer of small capacity.
 * @when Elements are put and got over several laps of the buffer.
 * @then Each reference reports the position of its element in the stream,
 * the same for its put and its get; an empty reference reports zero.
 */
TEST_F(CircularBufferTest, Position) {
  constexpr size_t capacity = 3;
  CircularBuffer<Data> testee(capacity);

  for (size_t pos = 0; pos < capacity * 4; ++pos) {
    {
      auto ref_put = testee.put('x');
      ASSERT_TRUE(ref_put);
      EXPECT_EQ(ref_put.position(), pos);
    }
    auto ref_get = testee.get();
    ASSERT_TRUE(ref_get);
    EXPECT_EQ(ref_get.position(), pos);
  }

  auto ref_none = testee.get();
  EXPECT_FALSE(ref_none);
  EXPECT_EQ(ref_none.position(), 0);
}

/**
 * @brief Test requesting slots for writing.
 *
 * @given A CircularBuffer with padding, so that a slot spans several lines.
 * @when Elements are put with the claimed slot requested for writing, and
 *       the next slot is requested after every put, both by more bytes than
 *       a slot has.
 * @then The elements and their positions are the same as without the
 *       requests.
 */
TEST_F(CircularBufferTest, Prefetch) {
  constexpr size_t capacity = 3;
  CircularBuffer<Data> testee(capacity, 200);

  for (size_t pos = 0; pos < capacity * 4; ++pos) {
    const auto filler = static_cast<char>('a' + pos);
    {
      auto ref_put = testee.put<4096>(filler);
      ASSERT_TRUE(ref_put);
      EXPECT_EQ(ref_put.position(), pos);
    }
    testee.prefetch(pos + 1, 0, 4096);
    auto ref_get = testee.get();
    ASSERT_TRUE(ref_get);
    EXPECT_EQ(ref_get.position(), pos);
    EXPECT_EQ(*ref_get, Data(filler));
  }
}

/**
 * @brief Test concurrent access to the buffer (multi-threaded).
 *
 * @given A CircularBuffer shared between producer and consumer threads.
 * @when The producer adds data while the consumer retrieves it.
 * @then Concurrent operations complete without errors (data races are
 *       caught by sanitizers).
 */
TEST_F(CircularBufferTest, PutGetMt) {
  size_t capacity = 10;

  CircularBuffer<Data> testee(capacity);

  std::atomic_size_t i = 0;
  std::atomic_size_t n = 100;

#if __cplusplus >= 202002L
  std::latch latch(3);
#endif

  std::thread prod([&] {
#if __cplusplus >= 202002L
    latch.arrive_and_wait();
#endif
    while (i < n) {
      print("w", i);
      if (auto ref = testee.put('0')) {
        ++i;
        print(
            "put ", ref->c(), " [", testee.size(), " | ", testee.avail(), "]");
      }
      std::this_thread::sleep_for(randomDelay());
    }
  });

  std::thread cons([&] {
#if __cplusplus >= 202002L
    latch.arrive_and_wait();
#endif
    while (i < n) {
      print("r");
      if (auto ref = testee.get()) {
        print(
            "get ", ref->c(), " [", testee.size(), " | ", testee.avail(), "]");
      }
      std::this_thread::sleep_for(randomDelay());
    }
  });

#if __cplusplus >= 202002L
  latch.arrive_and_wait();
#endif
  prod.join();
  cons.join();
}

/**
 * @brief Test that an element is not consumed before it is published.
 *
 * @given A CircularBuffer with a single producer and consumer.
 * @when The producer holds its element unpublished for a second, and the
 *       consumer tries to get it meanwhile.
 * @then The consumer gets nothing.
 */
TEST_F(CircularBufferTest, Mutual) {
  size_t capacity = 10;

  CircularBuffer<Data> testee(capacity);

#if __cplusplus >= 202002L
  std::latch latch(3);
#endif

  std::thread prod([&] {
#if __cplusplus >= 202002L
    latch.arrive_and_wait();
#endif
    if (auto ref = testee.put('*')) {
      print("put ", ref->c(), " [", testee.size(), " | ", testee.avail(), "]");
      std::this_thread::sleep_for(std::chrono::milliseconds(1000));
    }
  });

  std::thread cons([&] {
#if __cplusplus >= 202002L
    latch.arrive_and_wait();
#endif
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    auto ref = testee.get();
    EXPECT_FALSE(ref);  // Not published while the producer holds it
  });

#if __cplusplus >= 202002L
  latch.arrive_and_wait();
#endif
  prod.join();
  cons.join();
}

/**
 * @brief Test reading in place and releasing together by the only consumer.
 *
 * @given A CircularBuffer with a few published elements and one claimed but
 *       not published.
 * @when The consumer reads the published ones in place and releases them.
 * @then It sees which positions are published and which are claimed, the
 *       elements stay until released, and released slots take new elements.
 */
TEST_F(CircularBufferTest, SingleConsumer) {
  const size_t capacity = 4;
  CircularBuffer<Data> testee(capacity);

  for (char c : {'a', 'b', 'c'}) {
    ASSERT_TRUE(testee.put(c));
  }
  {
    auto claimed = testee.put('d');  // Published when it goes out of scope
    ASSERT_TRUE(claimed);

    EXPECT_EQ(testee.head(), 0u);
    EXPECT_EQ(testee.tail(), 4u);
    EXPECT_TRUE(testee.ready(0));
    EXPECT_TRUE(testee.ready(2));
    EXPECT_FALSE(testee.ready(3));
    EXPECT_EQ(testee.at(0).c(), 'a');
    EXPECT_EQ(testee.at(2).c(), 'c');
    EXPECT_FALSE(testee.put('x'));  // Full: nothing released yet
  }
  EXPECT_TRUE(testee.ready(3));
  EXPECT_EQ(testee.size(), 4u);

  testee.release(2);
  EXPECT_EQ(testee.head(), 2u);
  EXPECT_EQ(testee.size(), 2u);
  EXPECT_EQ(testee.at(2).c(), 'c');  // Not released, still there

  ASSERT_TRUE(testee.put('e'));
  ASSERT_TRUE(testee.put('f'));
  EXPECT_FALSE(testee.put('g'));
  EXPECT_TRUE(testee.ready(5));
  EXPECT_EQ(testee.at(4).c(), 'e');
  EXPECT_EQ(testee.at(5).c(), 'f');

  testee.release(6);
  EXPECT_EQ(testee.size(), 0u);
  EXPECT_FALSE(testee.ready(6));
  EXPECT_EQ(testee.tail(), 6u);
}
