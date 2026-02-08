#pragma once

#include <atomic>
#include <cstddef>
#include <limits>
#include <memory>
#include <new>
#include <stdexcept>
#include <type_traits>

// Cache line size for alignment - use hardware_destructive_interference_size if available
#ifdef __cpp_lib_hardware_interference_size
    constexpr std::size_t CACHE_LINE_SIZE = std::hardware_destructive_interference_size;
#else
    constexpr std::size_t CACHE_LINE_SIZE = 64;
#endif

namespace lockfree {

/**
 * @brief Ultra-low latency lock-free MPMC (Multi-Producer Multi-Consumer) bounded queue
 * 
 * This queue is designed for high-frequency trading and other latency-critical applications.
 * It uses a fixed-size circular buffer with atomic sequence numbers to achieve lock-free
 * concurrent access from multiple producers and consumers.
 * 
 * Key features:
 * - Lock-free guarantees (wait-free for single producer/consumer scenarios)
 * - Cache-line padding to prevent false sharing
 * - Explicit memory ordering for optimal performance
 * - Zero dynamic allocation after construction
 * - Bounded capacity known at compile time
 * 
 * @tparam T The type of elements stored in the queue (must be movable)
 * @tparam Capacity The maximum number of elements the queue can hold (must be power of 2)
 */
template<typename T, std::size_t Capacity>
class MPMCQueue {
    static_assert((Capacity > 0) && ((Capacity & (Capacity - 1)) == 0),
                  "Capacity must be a power of 2");
    static_assert(std::is_move_constructible_v<T>,
                  "T must be move constructible");

private:
    /**
     * @brief Cell structure holding both data and sequence number
     * 
     * The sequence number is used to coordinate access between producers and consumers.
     * - For producers: can write when seq == pos
     * - For consumers: can read when seq == pos + 1
     */
    struct alignas(CACHE_LINE_SIZE) Cell {
        std::atomic<std::size_t> sequence;
        T data;
        
        Cell() : sequence(0) {}
    };

    // Mask for fast modulo operation (works because Capacity is power of 2)
    static constexpr std::size_t INDEX_MASK = Capacity - 1;

    // Cache-line aligned buffer to store cells
    alignas(CACHE_LINE_SIZE) std::array<Cell, Capacity> buffer_;
    
    // Separate cache lines for head and tail to prevent false sharing
    alignas(CACHE_LINE_SIZE) std::atomic<std::size_t> enqueue_pos_;
    alignas(CACHE_LINE_SIZE) std::atomic<std::size_t> dequeue_pos_;

public:
    /**
     * @brief Construct an MPMC queue
     * 
     * Initializes all cells with their sequence numbers set to their positions.
     */
    MPMCQueue() : enqueue_pos_(0), dequeue_pos_(0) {
        // Initialize sequence numbers for each cell
        for (std::size_t i = 0; i < Capacity; ++i) {
            buffer_[i].sequence.store(i, std::memory_order_relaxed);
        }
    }

    // Non-copyable and non-movable (contains atomics)
    MPMCQueue(const MPMCQueue&) = delete;
    MPMCQueue& operator=(const MPMCQueue&) = delete;
    MPMCQueue(MPMCQueue&&) = delete;
    MPMCQueue& operator=(MPMCQueue&&) = delete;

    /**
     * @brief Attempt to enqueue an element (copy version)
     * 
     * This is a lock-free operation that may fail if the queue is full.
     * The algorithm uses compare-and-swap on the enqueue position combined
     * with sequence number checking to coordinate multiple producers.
     * 
     * @param item The item to enqueue
     * @return true if the item was successfully enqueued, false if queue is full
     */
    [[nodiscard]] bool try_enqueue(const T& item) {
        Cell* cell;
        std::size_t pos = enqueue_pos_.load(std::memory_order_relaxed);
        
        for (;;) {
            cell = &buffer_[pos & INDEX_MASK];
            std::size_t seq = cell->sequence.load(std::memory_order_acquire);
            std::intptr_t diff = static_cast<std::intptr_t>(seq) - static_cast<std::intptr_t>(pos);
            
            if (diff == 0) {
                // Cell is ready for writing
                // Try to claim this position
                if (enqueue_pos_.compare_exchange_weak(pos, pos + 1, std::memory_order_relaxed)) {
                    break;
                }
            } else if (diff < 0) {
                // Queue is full
                return false;
            } else {
                // Another producer claimed this position, try next
                pos = enqueue_pos_.load(std::memory_order_relaxed);
            }
        }
        
        // We own this cell now, write the data
        cell->data = item;
        
        // Release the cell to consumers
        cell->sequence.store(pos + 1, std::memory_order_release);
        return true;
    }

    /**
     * @brief Attempt to enqueue an element (move version)
     * 
     * @param item The item to enqueue (will be moved)
     * @return true if the item was successfully enqueued, false if queue is full
     */
    [[nodiscard]] bool try_enqueue(T&& item) {
        Cell* cell;
        std::size_t pos = enqueue_pos_.load(std::memory_order_relaxed);
        
        for (;;) {
            cell = &buffer_[pos & INDEX_MASK];
            std::size_t seq = cell->sequence.load(std::memory_order_acquire);
            std::intptr_t diff = static_cast<std::intptr_t>(seq) - static_cast<std::intptr_t>(pos);
            
            if (diff == 0) {
                if (enqueue_pos_.compare_exchange_weak(pos, pos + 1, std::memory_order_relaxed)) {
                    break;
                }
            } else if (diff < 0) {
                return false;
            } else {
                pos = enqueue_pos_.load(std::memory_order_relaxed);
            }
        }
        
        cell->data = std::move(item);
        cell->sequence.store(pos + 1, std::memory_order_release);
        return true;
    }

    /**
     * @brief Attempt to dequeue an element
     * 
     * This is a lock-free operation that may fail if the queue is empty.
     * Multiple consumers can safely call this method concurrently.
     * 
     * @param item Reference to store the dequeued item
     * @return true if an item was successfully dequeued, false if queue is empty
     */
    [[nodiscard]] bool try_dequeue(T& item) {
        Cell* cell;
        std::size_t pos = dequeue_pos_.load(std::memory_order_relaxed);
        
        for (;;) {
            cell = &buffer_[pos & INDEX_MASK];
            std::size_t seq = cell->sequence.load(std::memory_order_acquire);
            std::intptr_t diff = static_cast<std::intptr_t>(seq) - static_cast<std::intptr_t>(pos + 1);
            
            if (diff == 0) {
                // Cell is ready for reading
                // Try to claim this position
                if (dequeue_pos_.compare_exchange_weak(pos, pos + 1, std::memory_order_relaxed)) {
                    break;
                }
            } else if (diff < 0) {
                // Queue is empty
                return false;
            } else {
                // Another consumer claimed this position, try next
                pos = dequeue_pos_.load(std::memory_order_relaxed);
            }
        }
        
        // We own this cell now, read the data
        item = std::move(cell->data);
        
        // Release the cell back to producers
        cell->sequence.store(pos + INDEX_MASK + 1, std::memory_order_release);
        return true;
    }

    /**
     * @brief Get the capacity of the queue
     * @return The maximum number of elements the queue can hold
     */
    [[nodiscard]] constexpr std::size_t capacity() const noexcept {
        return Capacity;
    }

    /**
     * @brief Estimate the current size of the queue
     * 
     * WARNING: This is inherently racy in a concurrent environment and should
     * only be used for monitoring/debugging purposes, not for synchronization.
     * 
     * @return Approximate number of elements in the queue
     */
    [[nodiscard]] std::size_t size_approx() const noexcept {
        std::size_t head = enqueue_pos_.load(std::memory_order_relaxed);
        std::size_t tail = dequeue_pos_.load(std::memory_order_relaxed);
        
        if (head >= tail) {
            return head - tail;
        } else {
            // Handle overflow case
            return (std::numeric_limits<std::size_t>::max() - tail) + head + 1;
        }
    }

    /**
     * @brief Check if the queue is empty (approximate)
     * 
     * WARNING: This is racy and may return stale information.
     * 
     * @return true if the queue appears empty
     */
    [[nodiscard]] bool empty_approx() const noexcept {
        return size_approx() == 0;
    }
};

} // namespace lockfree
