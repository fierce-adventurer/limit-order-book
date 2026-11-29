#pragma once
#include "Types.hpp"
#include "Order.hpp"
#include "Trade.hpp"
#include "Portfolio.hpp"
#include "OrderBook.hpp"
#include <deque>
#include <optional>
#include <iostream>

namespace lob {
class SmaCrossoverStrategy {
public: 
    SmaCrossoverStrategy(size_t short_window = 5,
                         size_t long_window = 20, 
                         Quantity trade_size = 10,
                         double initial_cash = 100000.0)
        : short_window_(short_window),
          long_window_(long_window),
          trade_size_(trade_size),
          portfolio_(initial_cash, 5.0){}

    std::optional<Order> on_market_trade(const Trade& trade, OrderId strategy_order_id){
        Price price = trade.price;
        portfolio_.update_market_price(price);

        prices_.push_back(price);
        running_sum_long_ += price;
        running_sum_short_ += price;

        if(prices_.size() > short_window_){
            size_t old_short_idx = prices_.size() - short_window_ - 1;
            running_sum_short_ -= prices_[old_short_idx];
        }

        if(prices_.size() > long_window_){
            running_sum_long_ -= prices_.front();
            prices_.pop_front();
        }

        if(prices_.size() < long_window_){
            return std::nullopt;
        }

        double fast_sma = running_sum_short_ / static_cast<double>(short_window_);
        double slow_sma = running_sum_long_ / static_cast<double>(long_window_);

        bool was_fast_above = (prev_fast_sma_ >= prev_slow_sma_);
        bool is_fast_above = (fast_sma >= slow_sma);

        prev_fast_sma_ = fast_sma;
        prev_slow_sma_ = slow_sma;

        if(!initialized_){
            initialized_ = true;
            return std::nullopt;
        }

        if(!was_fast_above && is_fast_above){
            if(portfolio_.position() <= 0){
                return Order{strategy_order_id , 0 , trade_size_, Side::Buy, OrderType::Market, trade.timestamp};
            }
        }
        else if(was_fast_above && !is_fast_above){
            if(portfolio_.position() >= 0){
                return Order{strategy_order_id , 0 , trade_size_, Side::Sell, OrderType::Market, trade.timestamp};
            }
        }

        return std::nullopt;


    }

    void on_order_fill(Side side , Price price , Quantity qty) noexcept {
        portfolio_.on_trade(side, price , qty);
    }

    [[nodiscard]] const Portfolio& portfolio() const noexcept { return portfolio_;}
    [[nodiscard]] Portfolio& portfolio() noexcept { return portfolio_;}

private:
    size_t short_window_{5};
    size_t long_window_{20};
    Quantity trade_size_{10};
    Portfolio portfolio_;

    std::deque<Price> prices_{};
    double running_sum_short_{0.0};
    double running_sum_long_{0.0};

    double prev_fast_sma_{0.0};
    double prev_slow_sma_{0.0};
    bool initialized_{false};
};
}