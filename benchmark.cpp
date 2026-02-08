#include "mpmc_queue.hpp"
#include "simd_json_parser.hpp"
#include <iostream>
#include <thread>
#include <vector>
#include <chrono>
#include <queue>
#include <mutex>
#include <iomanip>
#include <algorithm>
#include <numeric>
#include <cmath>

using namespace lockfree;

// ANSI color codes
#define ANSI_CYAN "\033[36m"
#define ANSI_GREEN "\033[32m"
#define ANSI_YELLOW "\033[33m"
#define ANSI_RESET "\033[0m"

// Mutex-based queue for comparison
template<typename T>
class MutexQueue {
private:
    std::queue<T> queue_;
    std::mutex mutex_;
    std::size_t capacity_;

public:
    explicit MutexQueue(std::size_t capacity) : capacity_(capacity) {}
    MutexQueue() : capacity_(2048) {}  // Default capacity for templates

    bool try_enqueue(const T& item) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (queue_.size() >= capacity_) {
            return false;
        }
        queue_.push(item);
        return true;
    }

    bool try_enqueue(T&& item) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (queue_.size() >= capacity_) {
            return false;
        }
        queue_.push(std::move(item));
        return true;
    }

    bool try_dequeue(T& item) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (queue_.empty()) {
            return false;
        }
        item = std::move(queue_.front());
        queue_.pop();
        return true;
    }
};

// Timing utilities
struct BenchmarkResult {
    std::string name;
    double throughput_ops_per_sec;
    double avg_latency_ns;
    double p50_latency_ns;
    double p99_latency_ns;
    double p999_latency_ns;
};

class LatencyTracker {
private:
    std::vector<uint64_t> latencies_;

public:
    void record(uint64_t latency_ns) {
        latencies_.push_back(latency_ns);
    }

    double get_average() const {
        if (latencies_.empty()) return 0.0;
        return std::accumulate(latencies_.begin(), latencies_.end(), 0.0) / latencies_.size();
    }

    double get_percentile(double p) const {
        if (latencies_.empty()) return 0.0;
        
        std::vector<uint64_t> sorted = latencies_;
        std::sort(sorted.begin(), sorted.end());
        
        std::size_t index = static_cast<std::size_t>(sorted.size() * p);
        if (index >= sorted.size()) {
            index = sorted.size() - 1;
        }
        
        return static_cast<double>(sorted[index]);
    }
};

void print_result(const BenchmarkResult& result) {
    std::cout << std::left << std::setw(40) << result.name;
    std::cout << std::right << std::setw(15) << std::fixed << std::setprecision(2) 
              << (result.throughput_ops_per_sec / 1e6) << " Mops/s";
    std::cout << std::setw(12) << std::fixed << std::setprecision(0) 
              << result.avg_latency_ns << " ns";
    std::cout << std::setw(12) << result.p99_latency_ns << " ns";
    std::cout << std::setw(12) << result.p999_latency_ns << " ns\n";
}

// SPSC Benchmark
template<typename Queue>
BenchmarkResult benchmark_spsc(const std::string& name, std::size_t num_items) {
    Queue queue;
    LatencyTracker latency;
    
    auto start = std::chrono::high_resolution_clock::now();
    
    std::thread producer([&]() {
        for (std::size_t i = 0; i < num_items; ++i) {
            while (!queue.try_enqueue(i)) {
                std::this_thread::yield();
            }
        }
    });
    
    std::thread consumer([&]() {
        std::size_t received = 0;
        while (received < num_items) {
            std::size_t value;
            auto op_start = std::chrono::high_resolution_clock::now();
            
            if (queue.try_dequeue(value)) {
                auto op_end = std::chrono::high_resolution_clock::now();
                auto latency_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
                    op_end - op_start).count();
                latency.record(latency_ns);
                ++received;
            } else {
                std::this_thread::yield();
            }
        }
    });
    
    producer.join();
    consumer.join();
    
    auto end = std::chrono::high_resolution_clock::now();
    auto duration = std::chrono::duration_cast<std::chrono::microseconds>(end - start).count();
    
    BenchmarkResult result;
    result.name = name;
    result.throughput_ops_per_sec = (num_items * 1e6) / duration;
    result.avg_latency_ns = latency.get_average();
    result.p50_latency_ns = latency.get_percentile(0.50);
    result.p99_latency_ns = latency.get_percentile(0.99);
    result.p999_latency_ns = latency.get_percentile(0.999);
    
    return result;
}

// MPMC Benchmark
template<typename Queue>
BenchmarkResult benchmark_mpmc(const std::string& name, 
                               std::size_t num_producers, 
                               std::size_t num_consumers,
                               std::size_t items_per_producer) {
    Queue queue;
    std::atomic<std::size_t> total_enqueued{0};
    std::atomic<std::size_t> total_dequeued{0};
    std::size_t total_items = num_producers * items_per_producer;
    
    auto start = std::chrono::high_resolution_clock::now();
    
    // Producers
    std::vector<std::thread> producers;
    for (std::size_t p = 0; p < num_producers; ++p) {
        producers.emplace_back([&, p]() {
            std::size_t base = p * items_per_producer;
            for (std::size_t i = 0; i < items_per_producer; ++i) {
                while (!queue.try_enqueue(base + i)) {
                    std::this_thread::yield();
                }
                total_enqueued.fetch_add(1, std::memory_order_relaxed);
            }
        });
    }
    
    // Consumers
    std::vector<std::thread> consumers;
    std::atomic<bool> all_consumed{false};
    
    for (std::size_t c = 0; c < num_consumers; ++c) {
        consumers.emplace_back([&]() {
            while (!all_consumed.load(std::memory_order_acquire)) {
                std::size_t value;
                if (queue.try_dequeue(value)) {
                    total_dequeued.fetch_add(1, std::memory_order_relaxed);
                } else {
                    std::this_thread::yield();
                }
            }
        });
    }
    
    // Wait for producers
    for (auto& t : producers) {
        t.join();
    }
    
    // Wait for all items to be consumed
    while (total_dequeued.load(std::memory_order_relaxed) < total_items) {
        std::this_thread::yield();
    }
    all_consumed.store(true, std::memory_order_release);
    
    // Wait for consumers
    for (auto& t : consumers) {
        t.join();
    }
    
    auto end = std::chrono::high_resolution_clock::now();
    auto duration = std::chrono::duration_cast<std::chrono::microseconds>(end - start).count();
    
    BenchmarkResult result;
    result.name = name;
    result.throughput_ops_per_sec = (total_items * 1e6) / duration;
    result.avg_latency_ns = 0;  // Not tracked in MPMC for simplicity
    result.p50_latency_ns = 0;
    result.p99_latency_ns = 0;
    result.p999_latency_ns = 0;
    
    return result;
}

// JSON parsing benchmark
void benchmark_json_parser() {
    std::cout << "\n" << ANSI_CYAN << "=== SIMD JSON Parser Benchmark ===" 
              << ANSI_RESET << "\n\n";
    
    SimdJsonParser parser;
    
    // Sample market data messages
    std::vector<std::string> test_messages = {
        R"({"symbol":"AAPL","price":150.25,"volume":1000000,"timestamp":1640000000})",
        R"({"type":"trade","symbol":"BTC-USD","price":42153.50,"size":0.5,"exchange":"COINBASE","timestamp":1640000000000})",
        R"({"id":12345,"side":"buy","price":100.50,"qty":1000,"account":"ACC001"})",
        R"({"event":"quote","bid":99.95,"ask":100.05,"bidSize":5000,"askSize":3000,"symbol":"EURUSD"})"
    };
    
    constexpr std::size_t ITERATIONS = 1000000;
    
    for (const auto& msg : test_messages) {
        auto start = std::chrono::high_resolution_clock::now();
        
        for (std::size_t i = 0; i < ITERATIONS; ++i) {
            auto obj = parser.parse(msg);
            // Prevent optimization
            volatile auto count = obj.count;
            (void)count;
        }
        
        auto end = std::chrono::high_resolution_clock::now();
        auto duration = std::chrono::duration_cast<std::chrono::nanoseconds>(end - start).count();
        
        double avg_time_ns = static_cast<double>(duration) / ITERATIONS;
        double throughput = (ITERATIONS * 1e9) / duration;
        
        std::cout << "Message length: " << std::setw(3) << msg.length() << " bytes  |  ";
        std::cout << "Avg parse time: " << std::setw(6) << std::fixed << std::setprecision(1) 
                  << avg_time_ns << " ns  |  ";
        std::cout << "Throughput: " << std::setw(8) << std::fixed << std::setprecision(2) 
                  << (throughput / 1e6) << " M parses/sec\n";
    }
}

// Integrated benchmark: Queue + JSON
void benchmark_queue_json_integration() {
    std::cout << "\n" << ANSI_CYAN << "=== Queue + JSON Integration Benchmark ===" 
              << ANSI_RESET << "\n\n";
    
    constexpr std::size_t NUM_MESSAGES = 500000;
    MPMCQueue<std::string, 1024> queue;
    SimdJsonParser parser;
    std::atomic<bool> producer_done{false};
    
    // Market data template
    const std::string msg_template = R"({"symbol":"AAPL","price":150.25,"volume":1000000,"timestamp":)";
    
    auto start = std::chrono::high_resolution_clock::now();
    
    // Producer: generate JSON messages
    std::thread producer([&]() {
        for (std::size_t i = 0; i < NUM_MESSAGES; ++i) {
            std::string msg = msg_template + std::to_string(1640000000000 + i) + "}";
            while (!queue.try_enqueue(std::move(msg))) {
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
                
                // Extract fields (simulating real processing)
                auto symbol = obj.get_string("symbol");
                auto price = obj.get_double("price");
                auto volume = obj.get_int("volume");
                auto timestamp = obj.get_int("timestamp");
                
                // Prevent optimization
                volatile bool valid = (symbol && price && volume && timestamp);
                (void)valid;
                
                ++count;
            } else {
                std::this_thread::yield();
            }
        }
    });
    
    producer.join();
    consumer.join();
    
    auto end = std::chrono::high_resolution_clock::now();
    auto duration = std::chrono::duration_cast<std::chrono::milliseconds>(end - start).count();
    
    double throughput = (NUM_MESSAGES * 1000.0) / duration;
    double avg_latency_us = (duration * 1000.0) / NUM_MESSAGES;
    
    std::cout << "Messages processed: " << NUM_MESSAGES << "\n";
    std::cout << "Total time: " << duration << " ms\n";
    std::cout << "Throughput: " << std::fixed << std::setprecision(2) 
              << (throughput / 1000.0) << " K msgs/sec\n";
    std::cout << "Avg latency: " << std::fixed << std::setprecision(2) 
              << avg_latency_us << " μs/msg\n";
}

int main() {
    std::cout << "\n" << ANSI_YELLOW 
              << "╔══════════════════════════════════════════════════════════════════════╗\n"
              << "║      Lock-Free MPMC Queue - Performance Benchmark Suite             ║\n"
              << "╚══════════════════════════════════════════════════════════════════════╝"
              << ANSI_RESET << "\n";
    
    // SPSC Benchmarks
    std::cout << "\n" << ANSI_CYAN << "=== Single Producer / Single Consumer ===" 
              << ANSI_RESET << "\n\n";
    std::cout << std::left << std::setw(40) << "Benchmark" 
              << std::right << std::setw(15) << "Throughput"
              << std::setw(12) << "Avg Lat"
              << std::setw(12) << "P99 Lat"
              << std::setw(12) << "P99.9 Lat\n";
    std::cout << std::string(91, '-') << "\n";
    
    constexpr std::size_t SPSC_ITEMS = 5000000;
    
    auto spsc_lockfree = benchmark_spsc<MPMCQueue<std::size_t, 1024>>(
        "Lock-Free MPMC Queue", SPSC_ITEMS);
    print_result(spsc_lockfree);
    
    auto spsc_mutex = benchmark_spsc<MutexQueue<std::size_t>>(
        "Mutex-Based Queue", SPSC_ITEMS);
    print_result(spsc_mutex);
    
    double speedup = spsc_lockfree.throughput_ops_per_sec / spsc_mutex.throughput_ops_per_sec;
    std::cout << "\n" << ANSI_GREEN << "Lock-free speedup: " 
              << std::fixed << std::setprecision(2) << speedup << "x" 
              << ANSI_RESET << "\n";
    
    // MPMC Benchmarks
    std::cout << "\n" << ANSI_CYAN << "=== Multi-Producer / Multi-Consumer ===" 
              << ANSI_RESET << "\n\n";
    std::cout << std::left << std::setw(40) << "Benchmark" 
              << std::right << std::setw(15) << "Throughput\n";
    std::cout << std::string(55, '-') << "\n";
    
    constexpr std::size_t ITEMS_PER_PRODUCER = 200000;
    
    // 2P/2C
    auto mpmc_2p2c_lockfree = benchmark_mpmc<MPMCQueue<std::size_t, 2048>>(
        "Lock-Free (2 prod / 2 cons)", 2, 2, ITEMS_PER_PRODUCER);
    print_result(mpmc_2p2c_lockfree);
    
    auto mpmc_2p2c_mutex = benchmark_mpmc<MutexQueue<std::size_t>>(
        "Mutex-Based (2 prod / 2 cons)", 2, 2, ITEMS_PER_PRODUCER);
    print_result(mpmc_2p2c_mutex);
    
    speedup = mpmc_2p2c_lockfree.throughput_ops_per_sec / mpmc_2p2c_mutex.throughput_ops_per_sec;
    std::cout << ANSI_GREEN << "Speedup: " << std::fixed << std::setprecision(2) 
              << speedup << "x" << ANSI_RESET << "\n\n";
    
    // 4P/4C
    auto mpmc_4p4c_lockfree = benchmark_mpmc<MPMCQueue<std::size_t, 2048>>(
        "Lock-Free (4 prod / 4 cons)", 4, 4, ITEMS_PER_PRODUCER);
    print_result(mpmc_4p4c_lockfree);
    
    auto mpmc_4p4c_mutex = benchmark_mpmc<MutexQueue<std::size_t>>(
        "Mutex-Based (4 prod / 4 cons)", 4, 4, ITEMS_PER_PRODUCER);
    print_result(mpmc_4p4c_mutex);
    
    speedup = mpmc_4p4c_lockfree.throughput_ops_per_sec / mpmc_4p4c_mutex.throughput_ops_per_sec;
    std::cout << ANSI_GREEN << "Speedup: " << std::fixed << std::setprecision(2) 
              << speedup << "x" << ANSI_RESET << "\n\n";
    
    // 8P/8C
    auto mpmc_8p8c_lockfree = benchmark_mpmc<MPMCQueue<std::size_t, 2048>>(
        "Lock-Free (8 prod / 8 cons)", 8, 8, ITEMS_PER_PRODUCER / 2);
    print_result(mpmc_8p8c_lockfree);
    
    auto mpmc_8p8c_mutex = benchmark_mpmc<MutexQueue<std::size_t>>(
        "Mutex-Based (8 prod / 8 cons)", 8, 8, ITEMS_PER_PRODUCER / 2);
    print_result(mpmc_8p8c_mutex);
    
    speedup = mpmc_8p8c_lockfree.throughput_ops_per_sec / mpmc_8p8c_mutex.throughput_ops_per_sec;
    std::cout << ANSI_GREEN << "Speedup: " << std::fixed << std::setprecision(2) 
              << speedup << "x" << ANSI_RESET << "\n";
    
    // JSON Parser Benchmarks
    benchmark_json_parser();
    
    // Integration Benchmark
    benchmark_queue_json_integration();
    
    std::cout << "\n" << ANSI_GREEN 
              << "Benchmark suite completed successfully!" 
              << ANSI_RESET << "\n\n";
    
    return 0;
}
