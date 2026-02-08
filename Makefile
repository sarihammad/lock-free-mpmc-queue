# Compiler and flags
CXX = g++
CXXFLAGS = -std=c++20 -Wall -Wextra -Wpedantic
RELEASE_FLAGS = -O3 -march=native -DNDEBUG
DEBUG_FLAGS = -O0 -g3
LDFLAGS = -pthread

# Sanitizer flags
TSAN_FLAGS = -fsanitize=thread -fno-omit-frame-pointer
ASAN_FLAGS = -fsanitize=address -fno-omit-frame-pointer
UBSAN_FLAGS = -fsanitize=undefined -fno-omit-frame-pointer

# Targets
TARGETS = test_suite benchmark example_usage

# Default target
all: release

# Release build
release: CXXFLAGS += $(RELEASE_FLAGS)
release: $(TARGETS)

# Debug build
debug: CXXFLAGS += $(DEBUG_FLAGS)
debug: $(TARGETS)

# ThreadSanitizer build
tsan: CXXFLAGS += $(DEBUG_FLAGS) $(TSAN_FLAGS)
tsan: LDFLAGS += $(TSAN_FLAGS)
tsan: $(TARGETS)
	@echo "Running with ThreadSanitizer..."
	./test_suite

# AddressSanitizer build
asan: CXXFLAGS += $(DEBUG_FLAGS) $(ASAN_FLAGS)
asan: LDFLAGS += $(ASAN_FLAGS)
asan: $(TARGETS)
	@echo "Running with AddressSanitizer..."
	./test_suite

# UndefinedBehaviorSanitizer build
ubsan: CXXFLAGS += $(DEBUG_FLAGS) $(UBSAN_FLAGS)
ubsan: LDFLAGS += $(UBSAN_FLAGS)
ubsan: $(TARGETS)
	@echo "Running with UndefinedBehaviorSanitizer..."
	./test_suite

# Build individual targets
test_suite: test_suite.cpp mpmc_queue.hpp simd_json_parser.hpp
	$(CXX) $(CXXFLAGS) -o $@ $< $(LDFLAGS)

benchmark: benchmark.cpp mpmc_queue.hpp simd_json_parser.hpp
	$(CXX) $(CXXFLAGS) -o $@ $< $(LDFLAGS)

example_usage: example_usage.cpp mpmc_queue.hpp simd_json_parser.hpp
	$(CXX) $(CXXFLAGS) -o $@ $< $(LDFLAGS)

# Run tests
test: release
	@echo "Running test suite..."
	./test_suite

# Run benchmarks
bench: release
	@echo "Running benchmarks..."
	./benchmark

# Run example
run: release
	@echo "Running example..."
	./example_usage

# Clean
clean:
	rm -f $(TARGETS)
	rm -rf build/
	rm -f *.o

# Help
help:
	@echo "Available targets:"
	@echo "  make              - Build release version (default)"
	@echo "  make release      - Build with optimizations"
	@echo "  make debug        - Build with debug symbols"
	@echo "  make tsan         - Build and run with ThreadSanitizer"
	@echo "  make asan         - Build and run with AddressSanitizer"
	@echo "  make ubsan        - Build and run with UndefinedBehaviorSanitizer"
	@echo "  make test         - Build and run tests"
	@echo "  make bench        - Build and run benchmarks"
	@echo "  make run          - Build and run example"
	@echo "  make clean        - Remove built files"
	@echo "  make help         - Show this help"

.PHONY: all release debug tsan asan ubsan test bench run clean help
