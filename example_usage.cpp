#include "mpmc_queue.hpp"
#include "simd_json_parser.hpp"
#include <iostream>
#include <thread>
#include <vector>
#include <chrono>
#include <iomanip>
#include <atomic>
#include <random>

using namespace lockfree;

// Market data structure
struct MarketData {
    std::string symbol;
    double bid_price;
    double ask_price;
    int64_t bid_size;
    int64_t ask_size;
    int64_t timestamp;
};

// Order structure
struct Order {
    enum class Side { Buy, Sell };
    
    std::string symbol;
    Side side;
    double price;
    int64_t quantity;
    int64_t order_id;
};

// Statistics tracker
struct Statistics {
    std::atomic<uint64_t> messages_received{0};
    std::atomic<uint64_t> orders_generated{0};
    std::atomic<uint64_t> total_latency_ns{0};
    std::atomic<uint64_t> max_latency_ns{0};
    
    void print() const {
        uint64_t msgs = messages_received.load();
        uint64_t orders = orders_generated.load();
        uint64_t total_lat = total_latency_ns.load();
        uint64_t max_lat = max_latency_ns.load();
        
        std::cout << "\n╔═══════════════════════════════════════════════════════╗\n";
        std::cout << "║              Trading System Statistics               ║\n";
        std::cout << "╠═══════════════════════════════════════════════════════╣\n";
        std::cout << "║ Messages Received:     " << std::setw(30) << msgs << " ║\n";
        std::cout << "║ Orders Generated:      " << std::setw(30) << orders << " ║\n";
        
        if (msgs > 0) {
            double avg_latency = static_cast<double>(total_lat) / msgs;
            std::cout << "║ Avg Latency:           " << std::setw(24) << std::fixed 
                      << std::setprecision(2) << avg_latency << " ns ║\n";
            std::cout << "║ Max Latency:           " << std::setw(24) << max_lat << " ns ║\n";
            std::cout << "║ Avg Latency:           " << std::setw(24) << std::fixed 
                      << std::setprecision(2) << (avg_latency / 1000.0) << " μs ║\n";
        }
        
        std::cout << "╚═══════════════════════════════════════════════════════╝\n";
    }
};

/**
 * Market Data Feed Handler
 * Receives raw JSON messages from exchange, parses them, and forwards to strategy
 */
class FeedHandler {
private:
    MPMCQueue<std::string, 4096>& raw_queue_;
    MPMCQueue<MarketData, 4096>& market_data_queue_;
    SimdJsonParser parser_;
    std::atomic<bool>& running_;
    Statistics& stats_;

public:
    FeedHandler(MPMCQueue<std::string, 4096>& raw_queue,
                MPMCQueue<MarketData, 4096>& market_data_queue,
                std::atomic<bool>& running,
                Statistics& stats)
        : raw_queue_(raw_queue)
        , market_data_queue_(market_data_queue)
        , running_(running)
        , stats_(stats) {}

    void run() {
        while (running_.load(std::memory_order_acquire)) {
            std::string json;
            
            auto start = std::chrono::high_resolution_clock::now();
            
            if (raw_queue_.try_dequeue(json)) {
                // Parse JSON
                auto obj = parser_.parse(json);
                
                // Extract market data
                MarketData data;
                
                if (auto symbol = obj.get_string("symbol")) {
                    data.symbol = std::string(*symbol);
                }
                
                data.bid_price = obj.get_double("bid").value_or(0.0);
                data.ask_price = obj.get_double("ask").value_or(0.0);
                data.bid_size = obj.get_int("bid_size").value_or(0);
                data.ask_size = obj.get_int("ask_size").value_or(0);
                data.timestamp = obj.get_int("timestamp").value_or(0);
                
                // Forward to strategy
                while (!market_data_queue_.try_enqueue(data)) {
                    std::this_thread::yield();
                }
                
                auto end = std::chrono::high_resolution_clock::now();
                auto latency_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
                    end - start).count();
                
                stats_.messages_received.fetch_add(1, std::memory_order_relaxed);
                stats_.total_latency_ns.fetch_add(latency_ns, std::memory_order_relaxed);
                
                // Update max latency
                uint64_t current_max = stats_.max_latency_ns.load(std::memory_order_relaxed);
                while (latency_ns > current_max &&
                       !stats_.max_latency_ns.compare_exchange_weak(
                           current_max, latency_ns, std::memory_order_relaxed)) {
                    // Retry
                }
            } else {
                std::this_thread::yield();
            }
        }
    }
};

/**
 * Trading Strategy
 * Consumes market data and generates orders based on simple spread crossing logic
 */
class TradingStrategy {
private:
    MPMCQueue<MarketData, 4096>& market_data_queue_;
    MPMCQueue<Order, 4096>& order_queue_;
    std::atomic<bool>& running_;
    Statistics& stats_;
    int64_t next_order_id_;

public:
    TradingStrategy(MPMCQueue<MarketData, 4096>& market_data_queue,
                    MPMCQueue<Order, 4096>& order_queue,
                    std::atomic<bool>& running,
                    Statistics& stats)
        : market_data_queue_(market_data_queue)
        , order_queue_(order_queue)
        , running_(running)
        , stats_(stats)
        , next_order_id_(1) {}

    void run() {
        while (running_.load(std::memory_order_acquire)) {
            MarketData data;
            
            if (market_data_queue_.try_dequeue(data)) {
                // Simple strategy: if spread is tight, cross the spread
                double spread = data.ask_price - data.bid_price;
                double mid_price = (data.bid_price + data.ask_price) / 2.0;
                
                // If spread is less than 0.1% of mid price, generate an order
                if (spread < mid_price * 0.001 && data.bid_size > 0 && data.ask_size > 0) {
                    Order order;
                    order.symbol = data.symbol;
                    order.side = (data.bid_size > data.ask_size) ? Order::Side::Buy : Order::Side::Sell;
                    order.price = (order.side == Order::Side::Buy) ? data.ask_price : data.bid_price;
                    order.quantity = std::min(data.bid_size, data.ask_size) / 2;
                    order.order_id = next_order_id_++;
                    
                    while (!order_queue_.try_enqueue(order)) {
                        std::this_thread::yield();
                    }
                    
                    stats_.orders_generated.fetch_add(1, std::memory_order_relaxed);
                }
            } else {
                std::this_thread::yield();
            }
        }
    }
};

/**
 * Order Gateway
 * Sends orders to exchange (simulated)
 */
class OrderGateway {
private:
    MPMCQueue<Order, 4096>& order_queue_;
    std::atomic<bool>& running_;

public:
    OrderGateway(MPMCQueue<Order, 4096>& order_queue, std::atomic<bool>& running)
        : order_queue_(order_queue), running_(running) {}

    void run() {
        while (running_.load(std::memory_order_acquire)) {
            Order order;
            
            if (order_queue_.try_dequeue(order)) {
                // Simulate sending order to exchange
                // In real system, this would serialize and send via network
                (void)order;  // Suppress unused variable warning
            } else {
                std::this_thread::yield();
            }
        }
    }
};

/**
 * Market Data Simulator
 * Simulates an exchange feed generating market data updates
 */
class MarketDataSimulator {
private:
    MPMCQueue<std::string, 4096>& raw_queue_;
    std::atomic<bool>& running_;
    std::vector<std::string> symbols_;

public:
    MarketDataSimulator(MPMCQueue<std::string, 4096>& raw_queue,
                        std::atomic<bool>& running,
                        const std::vector<std::string>& symbols)
        : raw_queue_(raw_queue), running_(running), symbols_(symbols) {}

    void run() {
        std::random_device rd;
        std::mt19937 gen(rd());
        std::uniform_real_distribution<> price_dist(100.0, 200.0);
        std::uniform_real_distribution<> spread_dist(0.01, 0.10);
        std::uniform_int_distribution<> size_dist(100, 10000);
        std::uniform_int_distribution<> symbol_dist(0, symbols_.size() - 1);
        
        auto start_time = std::chrono::system_clock::now();
        
        while (running_.load(std::memory_order_acquire)) {
            // Generate market data update
            double mid_price = price_dist(gen);
            double half_spread = spread_dist(gen) / 2.0;
            
            std::string symbol = symbols_[symbol_dist(gen)];
            double bid = mid_price - half_spread;
            double ask = mid_price + half_spread;
            int64_t bid_size = size_dist(gen);
            int64_t ask_size = size_dist(gen);
            
            auto now = std::chrono::system_clock::now();
            auto timestamp = std::chrono::duration_cast<std::chrono::milliseconds>(
                now.time_since_epoch()).count();
            
            // Create JSON message
            std::ostringstream oss;
            oss << R"({"symbol":")" << symbol 
                << R"(","bid":)" << std::fixed << std::setprecision(2) << bid
                << R"(,"ask":)" << ask
                << R"(,"bid_size":)" << bid_size
                << R"(,"ask_size":)" << ask_size
                << R"(,"timestamp":)" << timestamp
                << "}";
            
            while (!raw_queue_.try_enqueue(oss.str())) {
                std::this_thread::yield();
            }
            
            // Throttle to simulate realistic feed rates (e.g., 100K updates/sec)
            std::this_thread::sleep_for(std::chrono::microseconds(10));
        }
    }
};

int main() {
    std::cout << "\n╔══════════════════════════════════════════════════════════════════╗\n";
    std::cout << "║     High-Frequency Trading System Simulation                     ║\n";
    std::cout << "║     Lock-Free MPMC Queue + SIMD JSON Parser                      ║\n";
    std::cout << "╚══════════════════════════════════════════════════════════════════╝\n\n";
    
    // System components
    MPMCQueue<std::string, 4096> raw_feed_queue;
    MPMCQueue<MarketData, 4096> market_data_queue;
    MPMCQueue<Order, 4096> order_queue;
    
    std::atomic<bool> running{true};
    Statistics stats;
    
    std::vector<std::string> symbols = {"AAPL", "GOOGL", "MSFT", "AMZN", "TSLA", "META", "NVDA", "AMD"};
    
    std::cout << "Starting system components...\n";
    std::cout << "  - Market Data Simulator (generates exchange feed)\n";
    std::cout << "  - Feed Handlers (3 threads, parse JSON)\n";
    std::cout << "  - Trading Strategies (2 threads, generate orders)\n";
    std::cout << "  - Order Gateway (1 thread, send orders)\n\n";
    
    // Create components
    MarketDataSimulator simulator(raw_feed_queue, running, symbols);
    
    std::vector<FeedHandler> feed_handlers;
    std::vector<TradingStrategy> strategies;
    std::vector<OrderGateway> gateways;
    
    for (int i = 0; i < 3; ++i) {
        feed_handlers.emplace_back(raw_feed_queue, market_data_queue, running, stats);
    }
    
    for (int i = 0; i < 2; ++i) {
        strategies.emplace_back(market_data_queue, order_queue, running, stats);
    }
    
    gateways.emplace_back(order_queue, running);
    
    // Start threads
    std::thread sim_thread([&simulator]() { simulator.run(); });
    
    std::vector<std::thread> handler_threads;
    for (auto& handler : feed_handlers) {
        handler_threads.emplace_back([&handler]() { handler.run(); });
    }
    
    std::vector<std::thread> strategy_threads;
    for (auto& strategy : strategies) {
        strategy_threads.emplace_back([&strategy]() { strategy.run(); });
    }
    
    std::vector<std::thread> gateway_threads;
    for (auto& gateway : gateways) {
        gateway_threads.emplace_back([&gateway]() { gateway.run(); });
    }
    
    std::cout << "System running... (will run for 10 seconds)\n\n";
    
    // Run for 10 seconds
    auto start = std::chrono::steady_clock::now();
    auto last_print = start;
    
    while (true) {
        auto now = std::chrono::steady_clock::now();
        auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(now - start).count();
        
        if (elapsed >= 10) {
            break;
        }
        
        // Print stats every second
        auto since_last = std::chrono::duration_cast<std::chrono::seconds>(now - last_print).count();
        if (since_last >= 1) {
            std::cout << "Time: " << elapsed << "s  |  "
                      << "Messages: " << stats.messages_received.load() << "  |  "
                      << "Orders: " << stats.orders_generated.load() << "\n";
            last_print = now;
        }
        
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    
    std::cout << "\nShutting down system...\n";
    
    // Stop all threads
    running.store(false, std::memory_order_release);
    
    sim_thread.join();
    for (auto& t : handler_threads) t.join();
    for (auto& t : strategy_threads) t.join();
    for (auto& t : gateway_threads) t.join();
    
    // Print final statistics
    stats.print();
    
    std::cout << "\nSystem shutdown complete.\n\n";
    
    return 0;
}
