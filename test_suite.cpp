#include "mpmc_queue.hpp"
#include "simd_json_parser.hpp"
#include <iostream>
#include <thread>
#include <vector>
#include <random>
#include <atomic>
#include <chrono>
#include <cassert>
#include <sstream>

using namespace lockfree;

// ANSI color codes for test output
#define ANSI_GREEN "\033[32m"
#define ANSI_RED "\033[31m"
#define ANSI_YELLOW "\033[33m"
#define ANSI_RESET "\033[0m"

// Test result tracking
struct TestResult {
    std::string name;
    bool passed;
    std::string error_msg;
};

std::vector<TestResult> test_results;

void log_test(const std::string& name, bool passed, const std::string& error_msg = "") {
    test_results.push_back({name, passed, error_msg});
    
    if (passed) {
        std::cout << ANSI_GREEN << "[PASS] " << ANSI_RESET << name << "\n";
    } else {
        std::cout << ANSI_RED << "[FAIL] " << ANSI_RESET << name;
        if (!error_msg.empty()) {
            std::cout << ": " << error_msg;
        }
        std::cout << "\n";
    }
}

// Basic functionality tests
void test_basic_enqueue_dequeue() {
    MPMCQueue<int, 16> queue;
    
    // Test single enqueue/dequeue
    bool enqueued = queue.try_enqueue(42);
    assert(enqueued && "Enqueue should succeed");
    
    int value;
    bool dequeued = queue.try_dequeue(value);
    assert(dequeued && "Dequeue should succeed");
    assert(value == 42);
    
    log_test("Basic enqueue/dequeue", true);
}

void test_queue_full() {
    MPMCQueue<int, 4> queue;
    
    // Fill the queue
    for (int i = 0; i < 4; ++i) {
        bool success = queue.try_enqueue(i);
        assert(success && "Should be able to enqueue");
    }
    
    // Try to enqueue one more (should fail)
    bool overflow = queue.try_enqueue(999);
    
    log_test("Queue full detection", !overflow);
}

void test_queue_empty() {
    MPMCQueue<int, 4> queue;
    
    int value;
    bool underflow = queue.try_dequeue(value);
    
    log_test("Queue empty detection", !underflow);
}

void test_fifo_order() {
    MPMCQueue<int, 16> queue;
    
    // Enqueue sequential values
    for (int i = 0; i < 10; ++i) {
        bool success = queue.try_enqueue(i);
        assert(success && "Enqueue should succeed");
    }
    
    // Dequeue and verify order
    bool correct_order = true;
    for (int i = 0; i < 10; ++i) {
        int value;
        bool success = queue.try_dequeue(value);
        if (!success || value != i) {
            correct_order = false;
            break;
        }
    }
    
    log_test("FIFO ordering", correct_order);
}

void test_move_semantics() {
    MPMCQueue<std::string, 16> queue;
    
    std::string str = "Hello, World!";
    bool enqueued = queue.try_enqueue(std::move(str));
    assert(enqueued && "Enqueue should succeed");
    
    std::string result;
    bool dequeued = queue.try_dequeue(result);
    assert(dequeued && "Dequeue should succeed");
    
    bool correct = (result == "Hello, World!");
    log_test("Move semantics", correct);
}

// Multi-threaded stress tests
void test_spsc_stress() {
    constexpr std::size_t NUM_ITEMS = 1000000;
    MPMCQueue<uint64_t, 1024> queue;
    std::atomic<bool> producer_done{false};
    std::atomic<uint64_t> errors{0};
    
    // Producer thread
    std::thread producer([&]() {
        for (uint64_t i = 0; i < NUM_ITEMS; ++i) {
            while (!queue.try_enqueue(i)) {
                std::this_thread::yield();
            }
        }
        producer_done.store(true, std::memory_order_release);
    });
    
    // Consumer thread
    std::thread consumer([&]() {
        uint64_t expected = 0;
        while (expected < NUM_ITEMS) {
            uint64_t value;
            if (queue.try_dequeue(value)) {
                if (value != expected) {
                    ++errors;
                }
                ++expected;
            } else {
                std::this_thread::yield();
            }
        }
    });
    
    producer.join();
    consumer.join();
    
    bool passed = (errors.load() == 0);
    log_test("SPSC stress test (1M items)", passed, 
             passed ? "" : "Detected " + std::to_string(errors.load()) + " ordering errors");
}

void test_mpmc_stress() {
    constexpr std::size_t NUM_PRODUCERS = 4;
    constexpr std::size_t NUM_CONSUMERS = 4;
    constexpr std::size_t ITEMS_PER_PRODUCER = 100000;
    constexpr std::size_t TOTAL_ITEMS = NUM_PRODUCERS * ITEMS_PER_PRODUCER;
    
    MPMCQueue<uint64_t, 2048> queue;
    std::atomic<uint64_t> enqueued_count{0};
    std::atomic<uint64_t> dequeued_count{0};
    std::atomic<bool> producers_done{false};
    
    // Producer threads
    std::vector<std::thread> producers;
    for (std::size_t p = 0; p < NUM_PRODUCERS; ++p) {
        producers.emplace_back([&, p]() {
            uint64_t base = p * ITEMS_PER_PRODUCER;
            for (uint64_t i = 0; i < ITEMS_PER_PRODUCER; ++i) {
                while (!queue.try_enqueue(base + i)) {
                    std::this_thread::yield();
                }
                enqueued_count.fetch_add(1, std::memory_order_relaxed);
            }
        });
    }
    
    // Consumer threads
    std::vector<std::thread> consumers;
    std::atomic<bool> all_consumed{false};
    
    for (std::size_t c = 0; c < NUM_CONSUMERS; ++c) {
        consumers.emplace_back([&]() {
            while (!all_consumed.load(std::memory_order_acquire)) {
                uint64_t value;
                if (queue.try_dequeue(value)) {
                    dequeued_count.fetch_add(1, std::memory_order_relaxed);
                } else {
                    std::this_thread::yield();
                }
            }
        });
    }
    
    // Wait for all producers
    for (auto& t : producers) {
        t.join();
    }
    producers_done.store(true, std::memory_order_release);
    
    // Wait for all items to be consumed
    while (dequeued_count.load(std::memory_order_relaxed) < TOTAL_ITEMS) {
        std::this_thread::yield();
    }
    all_consumed.store(true, std::memory_order_release);
    
    // Wait for consumers
    for (auto& t : consumers) {
        t.join();
    }
    
    bool passed = (enqueued_count.load() == TOTAL_ITEMS && 
                   dequeued_count.load() == TOTAL_ITEMS);
    
    std::ostringstream msg;
    if (!passed) {
        msg << "Enqueued: " << enqueued_count.load() 
            << ", Dequeued: " << dequeued_count.load()
            << ", Expected: " << TOTAL_ITEMS;
    }
    
    log_test("MPMC stress test (4P/4C, 400K items)", passed, msg.str());
}

void test_high_contention() {
    constexpr std::size_t NUM_THREADS = 8;
    constexpr std::size_t OPERATIONS_PER_THREAD = 50000;
    
    MPMCQueue<int, 256> queue;
    std::atomic<uint64_t> successful_enqueues{0};
    std::atomic<uint64_t> successful_dequeues{0};
    
    std::vector<std::thread> threads;
    
    for (std::size_t i = 0; i < NUM_THREADS; ++i) {
        threads.emplace_back([&, i]() {
            std::mt19937 rng(i);
            std::uniform_int_distribution<int> dist(0, 1);
            
            for (std::size_t op = 0; op < OPERATIONS_PER_THREAD; ++op) {
                if (dist(rng) == 0) {
                    // Try enqueue
                    if (queue.try_enqueue(static_cast<int>(i))) {
                        successful_enqueues.fetch_add(1, std::memory_order_relaxed);
                    }
                } else {
                    // Try dequeue
                    int value;
                    if (queue.try_dequeue(value)) {
                        successful_dequeues.fetch_add(1, std::memory_order_relaxed);
                    }
                }
            }
        });
    }
    
    for (auto& t : threads) {
        t.join();
    }
    
    // Drain remaining items
    int value;
    while (queue.try_dequeue(value)) {
        successful_dequeues.fetch_add(1, std::memory_order_relaxed);
    }
    
    bool passed = (successful_enqueues.load() == successful_dequeues.load());
    
    std::ostringstream msg;
    if (!passed) {
        msg << "Enqueues: " << successful_enqueues.load() 
            << ", Dequeues: " << successful_dequeues.load();
    }
    
    log_test("High contention test (8 threads)", passed, msg.str());
}

// SIMD JSON parser tests
void test_json_simple_object() {
    SimdJsonParser parser;
    std::string json = R"({"symbol": "AAPL", "price": 150.25, "volume": 1000000})";
    
    auto obj = parser.parse(json);
    
    bool passed = (obj.count == 3);
    passed = passed && (obj.get_string("symbol") == "AAPL");
    passed = passed && (obj.get_double("price") == 150.25);
    passed = passed && (obj.get_int("volume") == 1000000);
    
    log_test("JSON simple object parsing", passed);
}

void test_json_market_data() {
    SimdJsonParser parser;
    std::string json = R"({
        "type": "trade",
        "symbol": "BTC-USD",
        "price": 42153.50,
        "size": 0.5,
        "timestamp": 1640000000000,
        "exchange": "COINBASE"
    })";
    
    auto obj = parser.parse(json);
    
    bool passed = (obj.count == 6);
    passed = passed && (obj.get_string("type") == "trade");
    passed = passed && (obj.get_string("symbol") == "BTC-USD");
    passed = passed && (obj.get_double("price") == 42153.50);
    passed = passed && (obj.get_double("size") == 0.5);
    
    log_test("JSON market data parsing", passed);
}

void test_json_types() {
    SimdJsonParser parser;
    std::string json = R"({
        "null_val": null,
        "bool_true": true,
        "bool_false": false,
        "int_val": 42,
        "double_val": 3.14159,
        "string_val": "hello"
    })";
    
    auto obj = parser.parse(json);
    
    bool passed = (obj.count == 6);
    
    auto* null_val = obj.find("null_val");
    passed = passed && (null_val && null_val->type == SimdJsonParser::ParsedValue::Type::Null);
    
    auto* bool_true = obj.find("bool_true");
    passed = passed && (bool_true && bool_true->type == SimdJsonParser::ParsedValue::Type::Boolean 
                        && bool_true->bool_value == true);
    
    auto* bool_false = obj.find("bool_false");
    passed = passed && (bool_false && bool_false->type == SimdJsonParser::ParsedValue::Type::Boolean 
                        && bool_false->bool_value == false);
    
    log_test("JSON type handling", passed);
}

void test_json_validation() {
    bool valid1 = SimdJsonParser::validate_structure_simd(R"({"key": "value"})");
    bool valid2 = SimdJsonParser::validate_structure_simd(R"([1, 2, 3])");
    bool invalid2 = SimdJsonParser::validate_structure_simd(R"({"key": "value"])");
    
    bool passed = valid1 && valid2 && !invalid2;
    
    log_test("JSON structure validation", passed);
}

// Integration test: Queue + JSON
void test_queue_json_integration() {
    constexpr std::size_t NUM_MESSAGES = 10000;
    MPMCQueue<std::string, 512> queue;
    SimdJsonParser parser;
    
    std::atomic<uint64_t> parse_errors{0};
    std::atomic<bool> producer_done{false};
    
    // Producer: generate JSON messages
    std::thread producer([&]() {
        for (std::size_t i = 0; i < NUM_MESSAGES; ++i) {
            std::ostringstream oss;
            oss << R"({"id": )" << i << R"(, "price": )" << (100.0 + i * 0.01) 
                << R"(, "qty": )" << (i * 10) << "}";
            
            while (!queue.try_enqueue(oss.str())) {
                std::this_thread::yield();
            }
        }
        producer_done.store(true, std::memory_order_release);
    });
    
    // Consumer: parse JSON messages
    std::thread consumer([&]() {
        std::size_t count = 0;
        while (count < NUM_MESSAGES) {
            std::string json;
            if (queue.try_dequeue(json)) {
                auto obj = parser.parse(json);
                
                // Validate parsed data
                auto id = obj.get_int("id");
                auto price = obj.get_double("price");
                auto qty = obj.get_int("qty");
                
                if (!id || !price || !qty) {
                    parse_errors.fetch_add(1, std::memory_order_relaxed);
                } else {
                    // Verify values
                    if (*id != static_cast<int64_t>(count) ||
                        std::abs(*price - (100.0 + count * 0.01)) > 0.001 ||
                        *qty != static_cast<int64_t>(count * 10)) {
                        parse_errors.fetch_add(1, std::memory_order_relaxed);
                    }
                }
                
                ++count;
            } else {
                std::this_thread::yield();
            }
        }
    });
    
    producer.join();
    consumer.join();
    
    bool passed = (parse_errors.load() == 0);
    log_test("Queue + JSON integration test (10K messages)", passed,
             passed ? "" : std::to_string(parse_errors.load()) + " parse/validation errors");
}

int main() {
    std::cout << "\n" << ANSI_YELLOW << "=== Lock-Free MPMC Queue Test Suite ===" 
              << ANSI_RESET << "\n\n";
    
    std::cout << "Running basic tests...\n";
    test_basic_enqueue_dequeue();
    test_queue_full();
    test_queue_empty();
    test_fifo_order();
    test_move_semantics();
    
    std::cout << "\nRunning concurrent stress tests...\n";
    test_spsc_stress();
    test_mpmc_stress();
    test_high_contention();
    
    std::cout << "\nRunning SIMD JSON parser tests...\n";
    test_json_simple_object();
    test_json_market_data();
    test_json_types();
    test_json_validation();
    
    std::cout << "\nRunning integration tests...\n";
    test_queue_json_integration();
    
    // Summary
    std::cout << "\n" << ANSI_YELLOW << "=== Test Summary ===" << ANSI_RESET << "\n";
    
    std::size_t passed = 0;
    std::size_t failed = 0;
    
    for (const auto& result : test_results) {
        if (result.passed) {
            ++passed;
        } else {
            ++failed;
        }
    }
    
    std::cout << "Total: " << test_results.size() << " tests\n";
    std::cout << ANSI_GREEN << "Passed: " << passed << ANSI_RESET << "\n";
    
    if (failed > 0) {
        std::cout << ANSI_RED << "Failed: " << failed << ANSI_RESET << "\n\n";
        std::cout << "Failed tests:\n";
        for (const auto& result : test_results) {
            if (!result.passed) {
                std::cout << "  - " << result.name;
                if (!result.error_msg.empty()) {
                    std::cout << ": " << result.error_msg;
                }
                std::cout << "\n";
            }
        }
        return 1;
    } else {
        std::cout << "\n" << ANSI_GREEN << "All tests passed! ✓" << ANSI_RESET << "\n\n";
        return 0;
    }
}
