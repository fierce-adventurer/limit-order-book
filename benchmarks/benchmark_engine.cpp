#include "lob/Types.hpp"
#include "lob/Order.hpp"
#include "lob/Trade.hpp"
#include "lob/MatchingEngine.hpp"
#include "lob/FastMatchingEngine.hpp"
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <random>
#include <string>
#include <vector>

namespace {
using namespace lob;

using Clock = std::chrono::steady_clock;

struct LatencyStats {
    std::string name;
    std::size_t count{0};
    double throughput_ops_sec{0.0};
    std::uint64_t p50_ns{0};
    std::uint64_t p90_ns{0};
    std::uint64_t p99_ns{0};
    std::uint64_t p999_ns{0};
    std::uint64_t max_ns{0};
};

template <typename T>
inline void do_not_optimize(const T& value){
    asm volatile("" : : "r,m"(value) : "memory");
}

LatencyStats compute_stats(const std::string& name, std::vector<std::uint64_t>& samples, double total_sec){
    LatencyStats s;
    s.name = name;
    s.count = samples.size();
    if(samples.empty()) return s;

    std::sort(samples.begin() , samples.end());
    s.throughput_ops_sec = (total_sec > 0.0) ? (static_cast<double>(s.count) / total_sec) : 0.0;
    s.p50_ns = samples[static_cast<std::size_t>(s.count * 0.50)];
    s.p90_ns  = samples[static_cast<std::size_t>(s.count * 0.90)];
    s.p99_ns  = samples[static_cast<std::size_t>(s.count * 0.99)];
    s.p999_ns = samples[static_cast<std::size_t>(s.count * 0.999)];
    s.max_ns = samples.back();
    return s;
}

void print_table(const std::string& title,
                 const std::vector<LatencyStats>& rows,
                 double overall_throughput) {
    std::cout << "\n==============================================================================================================\n";
    std::cout << "  " << title << "\n";
    std::cout << "  Overall End-to-End Workload Throughput: " << std::fixed << std::setprecision(0)
              << overall_throughput << " ops/sec\n";
    std::cout << "==============================================================================================================\n";
    std::cout << std::left  << std::setw(20) << "Operation Type"
              << std::right << std::setw(10) << "Count"
              << std::setw(18) << "Throughput (op/s)"
              << std::setw(11) << "p50 (ns)"
              << std::setw(11) << "p90 (ns)"
              << std::setw(11) << "p99 (ns)"
              << std::setw(12) << "p99.9 (ns)"
              << std::setw(12) << "Max (ns)" << "\n";
    std::cout << "--------------------------------------------------------------------------------------------------------------\n";
    for (const auto& r : rows) {
        std::cout << std::left  << std::setw(20) << r.name
                  << std::right << std::setw(10) << r.count
                  << std::setw(18) << std::fixed << std::setprecision(0) << r.throughput_ops_sec
                  << std::setw(11) << r.p50_ns
                  << std::setw(11) << r.p90_ns
                  << std::setw(11) << r.p99_ns
                  << std::setw(12) << r.p999_ns
                  << std::setw(12) << r.max_ns << "\n";
    }
    std::cout << "==============================================================================================================\n";
                 }

template <typename EngineT>
void run_workload(const std::string& title, bool bursty, std::size_t total_ops, std::uint64_t seed) {
    EngineT engine;
    for (std::size_t i = 1; i <= 2000; ++i) {
        Price p = (i % 2 == 0) ? (9990 - (i % 40)) : (10010 + (i % 40));
        Side s = (i % 2 == 0) ? Side::Buy : Side::Sell;
        engine.submit_order(Order{i, p, 25, s, OrderType::Limit, i});
    }

    std::vector<std::uint64_t> add_lat, cancel_lat, modify_lat, market_lat;
    add_lat.reserve(total_ops);
    cancel_lat.reserve(total_ops);
    modify_lat.reserve(total_ops);
    market_lat.reserve(total_ops);

    std::mt19937_64 rng(seed);
    std::exponential_distribution<double> poisson_gap(1.0);

    std::uniform_int_distribution<int> op_dist(1, 100);
    std::uniform_int_distribution<int> side_dist(0, 1);
    std::uniform_int_distribution<int> offset_dist(-15, 15);
    std::uniform_int_distribution<Quantity> qty_dist(1, 50);

    std::vector<OrderId> active_ids;
    active_ids.reserve(total_ops);

    Price mid = 10000;
    Timestamp sim_ts = 1'000'000;
    OrderId next_id = 100000;

    std::uint64_t add_ns_sum = 0, cancel_ns_sum = 0, modify_ns_sum = 0, market_ns_sum = 0;

    auto wall_start = Clock::now();
    for (std::size_t i = 0; i < total_ops; ++i) {

        bool in_burst = bursty && ((i % 5000) >= 4000);
        sim_ts += in_burst ? 10 : static_cast<Timestamp>(poisson_gap(rng) * 1000.0);

        if (i % 50 == 0) {
            int step = offset_dist(rng) / 5;
            if (step < 0 && mid <= static_cast<Price>(-step + 100)) {
                mid = 100;
            } else {
                mid = static_cast<Price>(static_cast<std::int64_t>(mid) + step);
            }
        }

        int roll = op_dist(rng);
        Side side = (side_dist(rng) == 0) ? Side::Buy : Side::Sell;
        Quantity qty = qty_dist(rng);

        int add_cutoff    = in_burst ? 30 : 55;
        int cancel_cutoff = in_burst ? 55 : 80;
        int modify_cutoff = in_burst ? 65 : 90;

        if (roll <= add_cutoff || active_ids.empty()) {
            Price p = static_cast<Price>(static_cast<std::int64_t>(mid) + offset_dist(rng));
            Order ord{next_id, p, qty, side, OrderType::Limit, sim_ts};
            active_ids.push_back(next_id++);

            auto t0 = Clock::now();
            engine.submit_order(ord);
            auto t1 = Clock::now();

            auto ns = static_cast<std::uint64_t>(
                std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count());
            add_lat.push_back(ns);
            add_ns_sum += ns;
        } else if (roll <= cancel_cutoff) {
            std::uniform_int_distribution<std::size_t> idx_dist(0, active_ids.size() - 1);
            std::size_t idx = idx_dist(rng);
            OrderId cid = active_ids[idx];
            active_ids[idx] = active_ids.back();
            active_ids.pop_back();

            auto t0 = Clock::now();
            bool ok = engine.cancel_order(cid);
            auto t1 = Clock::now();
            do_not_optimize(ok);

            auto ns = static_cast<std::uint64_t>(
                std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count());
            cancel_lat.push_back(ns);
            cancel_ns_sum += ns;
        } else if (roll <= modify_cutoff) {
            std::uniform_int_distribution<std::size_t> idx_dist(0, active_ids.size() - 1);
            OrderId mid_id = active_ids[idx_dist(rng)];
            Price new_p = static_cast<Price>(static_cast<std::int64_t>(mid) + offset_dist(rng));

            auto t0 = Clock::now();
            bool ok = engine.modify_order(mid_id, qty, new_p);
            auto t1 = Clock::now();
            do_not_optimize(ok);

            auto ns = static_cast<std::uint64_t>(
                std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count());
            modify_lat.push_back(ns);
            modify_ns_sum += ns;
        } else {
            Order ord{next_id++, 0, qty, side, OrderType::Market, sim_ts};

            auto t0 = Clock::now();
            engine.submit_order(ord);
            auto t1 = Clock::now();

            auto ns = static_cast<std::uint64_t>(
                std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count());
            market_lat.push_back(ns);
            market_ns_sum += ns;
        }
    }
    auto wall_end = Clock::now();
    double wall_sec = std::chrono::duration<double>(wall_end - wall_start).count();
    double overall_ops_sec = static_cast<double>(total_ops) / wall_sec;

    std::vector<LatencyStats> rows;
    rows.push_back(compute_stats("Add Limit Order", add_lat,    static_cast<double>(add_ns_sum) / 1e9));
    rows.push_back(compute_stats("Cancel Order",    cancel_lat, static_cast<double>(cancel_ns_sum) / 1e9));
    rows.push_back(compute_stats("Modify Order",    modify_lat, static_cast<double>(modify_ns_sum) / 1e9));
    rows.push_back(compute_stats("Market Match",    market_lat, static_cast<double>(market_ns_sum) / 1e9));

    print_table(title, rows, overall_ops_sec);
}

} 

int main() {
    std::cout << ">>> Pre-warming CPU caches & branch predictors (10,000 ops)...\n";
    {
        MatchingEngine warmup;
        for (std::size_t i = 1; i <= 10000; ++i) {
            warmup.submit_order(Order{i, 10000 + (i % 20), 10,
                                      (i % 2 == 0) ? Side::Buy : Side::Sell});
        }
    }

    run_workload<MatchingEngine>("BASELINE (STL): STEADY POISSON ORDER FLOW (200,000 ops)", false, 200000, 42);
    run_workload<FastMatchingEngine>("PHASE 2 (FLAT POOL): STEADY POISSON ORDER FLOW (200,000 ops)", false, 200000, 42);

    run_workload<MatchingEngine>("BASELINE (STL): BURSTY MICRO-STORM FLOW (200,000 ops)", true, 200000, 99);
    run_workload<FastMatchingEngine>("PHASE 2 (FLAT POOL): BURSTY MICRO-STORM FLOW (200,000 ops)", true, 200000, 99);
    return 0;
}
