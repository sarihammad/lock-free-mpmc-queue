# Quick Start Guide

## 5-Minute Setup

### 1. Build (Simple)

```bash
make
```

### 2. Run Tests

```bash
./test_suite
```

### 3. Run Benchmarks

```bash
./benchmark
```

### 4. Run Example

```bash
./example_usage
```

## Your First Program

```cpp
#include "mpmc_queue.hpp"
#include <iostream>
#include <thread>

using namespace lockfree;

int main() {
    // Create queue with 1024 capacity (must be power of 2)
    MPMCQueue<int, 1024> queue;
    
    // Producer thread
    std::thread producer([&]() {
        for (int i = 0; i < 100; ++i) {
            while (!queue.try_enqueue(i)) {
                std::this_thread::yield();
            }
        }
    });
    
    // Consumer thread
    std::thread consumer([&]() {
        for (int i = 0; i < 100; ++i) {
            int value;
            while (!queue.try_dequeue(value)) {
                std::this_thread::yield();
            }
            std::cout << "Received: " << value << "\n";
        }
    });
    
    producer.join();
    consumer.join();
    
    return 0;
}
```

Compile:
```bash
g++ -std=c++20 -O3 -pthread my_program.cpp -o my_program
```

## Common Use Cases

### Market Data Handler

```cpp
#include "mpmc_queue.hpp"
#include "simd_json_parser.hpp"

MPMCQueue<std::string, 4096> json_queue;
SimdJsonParser parser;

// In feed handler thread:
std::string json_msg = receive_from_exchange();
json_queue.try_enqueue(std::move(json_msg));

// In strategy thread:
std::string json;
if (json_queue.try_dequeue(json)) {
    auto data = parser.parse(json);
    auto price = data.get_double("price");
    auto volume = data.get_int("volume");
    // Make trading decision...
}
```

### Log Aggregator

```cpp
struct LogEntry {
    std::string message;
    uint64_t timestamp;
    int severity;
};

MPMCQueue<LogEntry, 8192> log_queue;

// In application threads:
LogEntry entry{msg, get_time(), WARN};
log_queue.try_enqueue(std::move(entry));

// In logger thread:
LogEntry entry;
while (running) {
    if (log_queue.try_dequeue(entry)) {
        write_to_disk(entry);
    }
}
```

## Build Options

### Release (Optimized)
```bash
make release
```

### Debug (With Symbols)
```bash
make debug
```

### With ThreadSanitizer (Detect Races)
```bash
make tsan
```

### With AddressSanitizer (Detect Memory Errors)
```bash
make asan
```

## CMake Build

For integration into larger projects:

```bash
mkdir build && cd build
cmake -DCMAKE_BUILD_TYPE=Release ..
make -j
make test
```

## Performance Tips

1. **Use Power-of-2 Capacities**: 256, 512, 1024, 2048, 4096
2. **Pin Threads to Cores**: Reduces context switches
3. **Avoid Spin-Waiting**: Use `std::this_thread::yield()`
4. **Batch Operations**: Better throughput than one-at-a-time
5. **Profile First**: Measure before optimizing

## Troubleshooting

### "Queue is slow"
- Check CPU frequency scaling (use `performance` governor)
- Ensure threads are on separate cores
- Profile with `perf` to find hotspots

### "Compilation fails"
- Ensure C++20 support: GCC 10+, Clang 11+
- Check for AVX2 support: Most CPUs after 2013

### "Tests fail intermittently"
- May indicate system is under load
- Try running with nice -20 for higher priority

## Next Steps

1. Read [README.md](README.md) for detailed documentation
2. Study [ARCHITECTURE.md](ARCHITECTURE.md) for theory
3. Customize for your use case
4. Profile and optimize

## Getting Help

- Review the test suite for usage patterns
- Check the example_usage.cpp for real-world scenario
- Read the inline documentation in header files

---

**Remember**: Lock-free programming is subtle. Always test thoroughly with ThreadSanitizer!
