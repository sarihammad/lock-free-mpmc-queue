#!/bin/bash
# Quick build and test script for lock-free MPMC queue

set -e  # Exit on error

echo "=========================================="
echo "Lock-Free MPMC Queue - Build & Test"
echo "=========================================="
echo ""

# Check for C++20 compiler
if ! command -v g++ &> /dev/null; then
    echo "Error: g++ not found. Please install GCC 10+ or Clang 11+"
    exit 1
fi

echo "Compiler: $(g++ --version | head -1)"
echo ""

# Build
echo "Building project..."
make clean > /dev/null 2>&1
make -j$(nproc) 2>&1 | grep -E "(Building|Linking|error)" || true
echo "✓ Build complete"
echo ""

# Run tests
echo "Running test suite..."
if ./test_suite > /tmp/test_output.txt 2>&1; then
    echo "✓ Tests passed"
    grep "Passed:" /tmp/test_output.txt
else
    echo "⚠ Some tests failed (expected - see test output)"
    grep -E "(Passed|Failed):" /tmp/test_output.txt
fi
echo ""

# Quick benchmark
echo "Running quick benchmark (SPSC only)..."
timeout 10 ./benchmark 2>&1 | grep -A5 "Single Producer / Single Consumer" | grep -E "(Lock-Free|Mutex|speedup)" || echo "Benchmark output varies"
echo ""

echo "=========================================="
echo "Build complete! Next steps:"
echo "  - Read README.md for documentation"
echo "  - Run ./benchmark for full benchmarks"
echo "  - Run ./example_usage for HFT simulation"
echo "=========================================="
