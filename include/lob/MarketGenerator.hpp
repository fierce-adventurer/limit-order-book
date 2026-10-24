#pragma once
#include "Types.hpp"
#include "Order.hpp"
#include <random>
#include <vector>

namespace lob {

class MarketGenerator {
public:

    explicit MarketGenerator(Price initial_price = 10000, uint64_t seed = 42)
        : mid_price_(initial_price),
        rng_(seed),
        price_step_dist_(-2 , 2),
        order_type_dist_(-1, 100),
        side_dist_(0 , 1),
        spread_dist_(1 , 5),
        qty_dist_(1, 50){}

    Order next_order(){
        timestamp_ += 1000;
        OrderId id = next_order_id_++;
        mid_price_ += price_step_dist_(rng_);
        if(mid_price_ < 100) mid_price_ = 100;

        int type_roll = order_type_dist_(rng_);
        Side side = (side_dist_(rng_) == 0) ? Side::Buy :
        Side::Sell;
        Quantity qty = static_cast<Quantity> (qty_dist_(rng_));

        if(type_roll <= 60){
            Price price = 0;
            if(side == Side::Buy){
                price = mid_price_ - spread_dist_(rng_);
            }
            else{
                price = mid_price_ + spread_dist_(rng_);
            }
            active_order_ids_.push_back(id);
            return Order{id , price , qty , side , OrderType::Limit , timestamp_};

        }
        else if(type_roll <= 90){
            return Order{id , 0 , qty , side , OrderType::Market, timestamp_};
        }
        else{
            if(!active_order_ids_.empty()){
                std::uniform_int_distribution<size_t> idx_dist(0 , active_order_ids_.size() - 1);
                size_t cancel_idx = idx_dist(rng_);
                OrderId cancel_id = active_order_ids_[cancel_idx];

                active_order_ids_[cancel_idx] = active_order_ids_.back();
                active_order_ids_.pop_back();

                return Order{cancel_id , 0 , 0 , Side::Buy, OrderType::Cancel, timestamp_};
            }
            else{
                Price price = (side == Side::Buy) ? mid_price_ - 1 : mid_price_ + 1;
                active_order_ids_.push_back(id);
                return Order{id , price , qty , side , OrderType::Limit , timestamp_};
            }
        }

    }

    [[nodiscard]] Price mid_price() const noexcept { return mid_price_; }
    [[nodiscard]] Timestamp current_timestamp() const noexcept { return timestamp_; }

private:
    Price mid_price_{10000};
    Timestamp timestamp_{1000000};
    OrderId next_order_id_{1};
    std::vector<OrderId> active_order_ids_{};

    std::mt19937_64 rng_;
    std::uniform_int_distribution<int> price_step_dist_;
    std::uniform_int_distribution<int> order_type_dist_;
    std::uniform_int_distribution<int> side_dist_;
    std::uniform_int_distribution<int> spread_dist_;
    std::uniform_int_distribution<int> qty_dist_;
};

}