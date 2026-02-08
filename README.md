# Ultra-Low Latency Lock-Free MPMC Queue

[![C++20](https://img.shields.io/badge/C%2B%2B-20-blue.svg)](https://en.cppreference.com/w/cpp/20)
[![License: MIT](https://img.shields.io/badge/License-MIT-yellow.svg)](https://opensource.org/licenses/MIT)

Lock-free, bounded MPMC queue with cache-line aware layout and explicit memory ordering. Designed for latency-sensitive systems.

## Highlights

- Lock-free multi-producer/multi-consumer
- Fixed-capacity ring buffer (power-of-2)
- No dynamic allocation on the hot path
- Cache-line padding to reduce false sharing
- C++20 atomics with clear acquire/release semantics

## Architecture

Based on Dmitry Vyukov’s bounded MPMC queue with per-slot sequence numbers. Producers and consumers coordinate via sequence counters, not locks, and positions advance monotonically.

## Usage

### Basic Example

```cpp
#include "mpmc_queue.hpp"

using namespace lockfree;

// Create a queue with capacity 1024 (must be power of 2)
MPMCQueue<int, 1024> queue;

// Producer
std::thread producer([&]() {
    for (int i = 0; i < 1000; ++i) {
        while (!queue.try_enqueue(i)) {
            // Queue full, retry
            std::this_thread::yield();
        }
    }
});

// Consumer
std::thread consumer([&]() {
    for (int i = 0; i < 1000; ++i) {
        int value;
        while (!queue.try_dequeue(value)) {
            // Queue empty, retry
            std::this_thread::yield();
        }
        // Process value...
    }
});

producer.join();
consumer.join();
```

### HFT Market Data Example

```cpp
#include "mpmc_queue.hpp"
#include "simd_json_parser.hpp"

using namespace lockfree;

// Queue for raw JSON messages
MPMCQueue<std::string, 4096> json_queue;

// Queue for parsed market data
struct MarketData {
    std::string symbol;
    double price;
    int64_t volume;
};
MPMCQueue<MarketData, 4096> data_queue;

// Feed handler thread
SimdJsonParser parser;
std::thread feed_handler([&]() {
    while (running) {
        std::string json;
        if (json_queue.try_dequeue(json)) {
            auto obj = parser.parse(json);
            
            MarketData data;
            data.symbol = std::string(*obj.get_string("symbol"));
            data.price = *obj.get_double("price");
            data.volume = *obj.get_int("volume");
            
            data_queue.try_enqueue(std::move(data));
        }
    }
});
```

## Building

### Requirements
- C++20 compatible compiler (GCC 10+, Clang 11+, MSVC 19.29+)
- CMake 3.15+
- For SIMD features: AVX2 support (most modern x86-64 CPUs)

### Quick Build

```bash
mkdir build && cd build
cmake -DCMAKE_BUILD_TYPE=Release ..
make -j

# Run tests
./test_suite

# Run benchmarks
./benchmark

# Run example
./example_usage
```

### Building with ThreadSanitizer

```bash
mkdir build_tsan && cd build_tsan
cmake -DENABLE_TSAN=ON -DCMAKE_BUILD_TYPE=Debug ..
make -j
./test_suite
```

### Building with AddressSanitizer

```bash
mkdir build_asan && cd build_asan
cmake -DENABLE_ASAN=ON -DCMAKE_BUILD_TYPE=Debug ..
make -j
./test_suite
```

## Optimization Guide

### Choosing Queue Capacity

- Use power-of-2 sizes
- Prefer sizes that fit in cache for low-latency paths
- Use larger sizes for burst absorption

### CPU Pinning

```cpp
#include <pthread.h>

void pin_thread_to_core(int core_id) {
    cpu_set_t cpuset;
    CPU_ZERO(&cpuset);
    CPU_SET(core_id, &cpuset);
    pthread_setaffinity_np(pthread_self(), sizeof(cpu_set_t), &cpuset);
}

// In your threads:
pin_thread_to_core(0);  // Pin feed handler to core 0
pin_thread_to_core(1);  // Pin strategy to core 1
```

### Reducing System Jitter

```bash
# Disable CPU frequency scaling
sudo cpupower frequency-set --governor performance

# Isolate cores for your application
# Add to kernel boot parameters: isolcpus=2,3,4,5

# Disable transparent huge pages
echo never | sudo tee /sys/kernel/mm/transparent_hugepage/enabled
```

## Testing

Run all tests:
```bash
./test_suite
```
## License

MIT License - see LICENSE file for details.

## Acknowledgments

- Dmitry Vyukov's bounded MPMC queue algorithm
- Herb Sutter's atomic weapons talks
- Intel's Threading Building Blocks for inspiration

## References

1. Vyukov, D. (2011). "Bounded MPMC queue"
2. Preshing, J. (2012). "An Introduction to Lock-Free Programming"
3. Williams, A. (2019). "C++ Concurrency in Action" (2nd Edition)
4. Intel (2023). "Intel 64 and IA-32 Architectures Optimization Reference Manual"
