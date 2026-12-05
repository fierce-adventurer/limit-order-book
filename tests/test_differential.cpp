#include "lob/Types.hpp"
#include "lob/Order.hpp"
#include "lob/Trade.hpp"
#include "lob/MatchingEngine.hpp"
#include <iostream>
#include <vector>
#include <random>
#include <algorithm>
#include <cassert>
#include <limits>

#define TEST_ASSERT(cond , msg) \
    do { \
        if(!(cond)){ \
            std::cerr << "DIFFERENTIAL TEST FAILED: " << msg << " (" << __FILE__ << ":" << __LINE__ << ")\n"; \
            std::exit(1); \
        } \
    } while (0)

namespace {
   
using namespace lob;

class NaiveReferenceEngine{
public:
    void submit_order(Order order){
        if(order.type == OrderType::Limit){
            match_limit(order);
        }
        else if(order.type == OrderType::Market){
            match_market(order);
        }
        else if(order.type == OrderType::Cancel){
            cancel_order(order.id);
        }
    }

    void cancel_order(OrderId id){
        auto it = std::find_if(orders_.begin() , orders_.end(),
                            [id](const Order& o) { return o.id == id;});
        if(it != orders_.end()){
            orders_.erase(it);
        }
    }

    [[nodiscard]] const std::vector<Trade>& trades() const noexcept {return trades_;}

private:
    void match_limit(Order& taker){
        if(taker.side == Side::Buy){
            match_buy(taker, false);
            if(taker.open_quantity > 0) orders_.push_back(taker);
        }
        else{
            match_sell(taker, false);
            if(taker.open_quantity > 0) orders_.push_back(taker);
        }
    }

    void match_market(Order& taker){
        if(taker.side == Side::Buy){
            match_buy(taker, true);
        }
        else{
            match_sell(taker, true);
        }
    }

    void match_buy(Order& taker , bool is_market){
        while(taker.open_quantity > 0){
            int best_idx = -1;
            Price lowest_price = std::numeric_limits<Price>::max();

            for(size_t i = 0 ; i < orders_.size(); ++i){
                if(orders_[i].side == Side::Sell){
                    if(orders_[i].price < lowest_price){
                        lowest_price = orders_[i].price;
                        best_idx = static_cast<int>(i);
                    }
                }
            }

            if(best_idx == -1) break;
            if(!is_market && taker.price < orders_[best_idx].price) break;

            Order& maker = orders_[best_idx];
            Quantity fill_qty = std::min(taker.open_quantity, maker.open_quantity);

            taker.fill(fill_qty);
            maker.fill(fill_qty);
            trades_.push_back(Trade{maker.id, taker.id, maker.price, fill_qty, taker.timestamp});

            if(maker.is_filled()){
                orders_.erase(orders_.begin() + best_idx);
            }
        }
    }

    void match_sell(Order& taker, bool is_market) {
        while (taker.open_quantity > 0) {
            int best_idx = -1;
            Price highest_price = 0;

            for (size_t i = 0; i < orders_.size(); ++i) {
                if (orders_[i].side == Side::Buy) {
                    if (orders_[i].price > highest_price) {
                        highest_price = orders_[i].price;
                        best_idx = static_cast<int>(i);
                    }
                }
            }

            if (best_idx == -1) break; 
            if (!is_market && taker.price > orders_[best_idx].price) break;

            Order& maker = orders_[best_idx];
            Quantity fill_qty = std::min(taker.open_quantity, maker.open_quantity);

            taker.fill(fill_qty);
            maker.fill(fill_qty);
            trades_.push_back(Trade{maker.id, taker.id, maker.price, fill_qty, taker.timestamp});

            if (maker.is_filled()) {
                orders_.erase(orders_.begin() + best_idx);
            }
        }
    }



    std::vector<Order> orders_{};
    std::vector<Trade> trades_{};

};

}

int main() {
    std::cout << "===============================================================\n";
    std::cout << "      RUNNING DIFFERENTIAL TESTING (RANDOMIZED FUZZ ORACLE)    \n";
    std::cout << "===============================================================\n";

    MatchingEngine       fast_engine;
    NaiveReferenceEngine naive_engine;

    // Use a fixed seed for 100% reproducible randomized tests
    std::mt19937_64 rng(1337);
    std::uniform_int_distribution<int> op_dist(1, 100);
    std::uniform_int_distribution<int> side_dist(0, 1);
    std::uniform_int_distribution<Price> price_dist(9950, 10050); // Tight price band for lots of crossings!
    std::uniform_int_distribution<Quantity> qty_dist(5, 50);

    std::vector<OrderId> active_ids;
    const size_t NUM_OPERATIONS = 5000;

    std::cout << ">>> Fuzzing both engines with " << NUM_OPERATIONS << " randomized operations...\n";

    for (size_t i = 1; i <= NUM_OPERATIONS; ++i) {
        OrderId id = i;
        int roll = op_dist(rng);
        Side side = (side_dist(rng) == 0) ? Side::Buy : Side::Sell;
        Price price = price_dist(rng);
        Quantity qty = qty_dist(rng);

        if (roll <= 60) {
            // Limit Order (60% probability)
            Order ord{id, price, qty, side, OrderType::Limit, i};
            active_ids.push_back(id);
            fast_engine.submit_order(ord);
            naive_engine.submit_order(ord);
        } else if (roll <= 85) {
            // Market Order (25% probability)
            Order ord{id, 0, qty, side, OrderType::Market, i};
            fast_engine.submit_order(ord);
            naive_engine.submit_order(ord);
        } else {
            // Cancellation (15% probability)
            if (!active_ids.empty()) {
                std::uniform_int_distribution<size_t> idx_dist(0, active_ids.size() - 1);
                size_t cancel_idx = idx_dist(rng);
                OrderId cancel_id = active_ids[cancel_idx];

                fast_engine.cancel_order(cancel_id);
                naive_engine.cancel_order(cancel_id);

                active_ids[cancel_idx] = active_ids.back();
                active_ids.pop_back();
            }
        }

        // Invariant check on the fast engine after every single operation!
        TEST_ASSERT(fast_engine.book().verify_invariants(), "Fast engine invariants violated!");
    }

    // --- VERIFICATION: Compare every single trade from both engines ---
    const auto& fast_trades = fast_engine.trades();
    const auto& naive_trades = naive_engine.trades();

    std::cout << ">>> Comparing execution records:\n";
    std::cout << "  - Optimized Engine Executed Trades : " << fast_trades.size() << "\n";
    std::cout << "  - Naive Reference Executed Trades  : " << naive_trades.size() << "\n";

    TEST_ASSERT(fast_trades.size() == naive_trades.size(), 
                "Total executed trades count mismatch between fast and naive engine!");

    for (size_t i = 0; i < fast_trades.size(); ++i) {
        const auto& ft = fast_trades[i];
        const auto& nt = naive_trades[i];

        TEST_ASSERT(ft.maker_order_id == nt.maker_order_id, "Maker Order ID mismatch!");
        TEST_ASSERT(ft.taker_order_id == nt.taker_order_id, "Taker Order ID mismatch!");
        TEST_ASSERT(ft.price == nt.price, "Execution price mismatch!");
        TEST_ASSERT(ft.quantity == nt.quantity, "Traded quantity mismatch!");
    }

    std::cout << "===============================================================\n";
    std::cout << "  DIFFERENTIAL TEST PASSED: 100% IDENTICAL EXECUTIONS!   \n";
    std::cout << "===============================================================\n";

    return 0;
}
