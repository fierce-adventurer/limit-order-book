#pragma once

#include "Types.hpp"
#include "Order.hpp"
#include "Trade.hpp"
#include "FlatOrderBook.hpp"
#include <algorithm>
#include <functional>
#include <vector>

namespace lob {


class FastMatchingEngine {
public:
    using TradeListener = std::function<void(const Trade&)>;

    explicit FastMatchingEngine(std::size_t pool_capacity = FlatOrderBook::DEFAULT_POOL,
                                std::size_t trade_reserve = 262144)
        : book_(pool_capacity) {
        trades_.reserve(trade_reserve);
    }

    void set_trade_listener(TradeListener listener) noexcept {
        trade_listener_ = std::move(listener);
    }

    void submit_order(Order order) {
        if (order.type == OrderType::Limit) {
            if (order.side == Side::Buy) {
                match_buy(order, false);
                if (order.open_quantity > 0) book_.add_order(order);
            } else {
                match_sell(order, false);
                if (order.open_quantity > 0) book_.add_order(order);
            }
        } else if (order.type == OrderType::Market) {
            if (order.side == Side::Buy) {
                match_buy(order, true);
            } else {
                match_sell(order, true);
            }
        } else if (order.type == OrderType::Cancel) {
            cancel_order(order.id);
        }
    }

    bool cancel_order(OrderId id) noexcept {
        return book_.cancel_order(id);
    }

    bool modify_order(OrderId id, Quantity new_quantity, Price new_price) {
        std::int32_t slot_idx = book_.find_slot(id);
        if (slot_idx < 0 || new_quantity == 0) return false;

        const Order& cur = book_.slot(slot_idx).order;
        Side side = cur.side;
        Price old_price = cur.price;
        Quantity old_qty = cur.open_quantity;

        if (new_price == old_price && new_quantity <= old_qty) {
            return book_.modify_order(id, new_quantity, new_price);
        }

        book_.cancel_order(id);
        Order updated{id, new_price, new_quantity, side, OrderType::Limit};
        submit_order(updated);
        return true;
    }

    [[nodiscard]] const FlatOrderBook& book() const noexcept { return book_; }
    [[nodiscard]] const std::vector<Trade>& trades() const noexcept { return trades_; }

private:
    void emit_trade(OrderId maker, OrderId taker, Price price, Quantity qty, Timestamp ts) {
        Trade trade{maker, taker, price, qty, ts};
        trades_.push_back(trade);
        if (trade_listener_) {
            trade_listener_(trade);
        }
    }

    void match_buy(Order& taker, bool is_market) {
        while (taker.open_quantity > 0 &&
               book_.best_ask_idx() < static_cast<std::int32_t>(FlatOrderBook::MAX_TICKS)) {
            std::uint32_t tick = static_cast<std::uint32_t>(book_.best_ask_idx());
            if (!is_market && taker.price < tick) break;

            FlatPriceLevel& level = book_.ask_level(tick);
            while (taker.open_quantity > 0 && !level.empty()) {
                std::int32_t maker_idx = level.head;
                Order& maker = book_.slot(maker_idx).order;
                Quantity fill_qty = std::min(taker.open_quantity, maker.open_quantity);

                taker.fill(fill_qty);
                maker.fill(fill_qty);
                book_.reduce_level_volume(Side::Sell, tick, fill_qty);
                emit_trade(maker.id, taker.id, maker.price, fill_qty, taker.timestamp);

                if (maker.is_filled()) {
                    book_.pop_front_slot(Side::Sell, tick);
                }
            }
        }
    }

    void match_sell(Order& taker, bool is_market) {
        while (taker.open_quantity > 0 && book_.best_bid_idx() >= 0) {
            std::uint32_t tick = static_cast<std::uint32_t>(book_.best_bid_idx());
            if (!is_market && taker.price > tick) break;

            FlatPriceLevel& level = book_.bid_level(tick);
            while (taker.open_quantity > 0 && !level.empty()) {
                std::int32_t maker_idx = level.head;
                Order& maker = book_.slot(maker_idx).order;
                Quantity fill_qty = std::min(taker.open_quantity, maker.open_quantity);

                taker.fill(fill_qty);
                maker.fill(fill_qty);
                book_.reduce_level_volume(Side::Buy, tick, fill_qty);
                emit_trade(maker.id, taker.id, maker.price, fill_qty, taker.timestamp);

                if (maker.is_filled()) {
                    book_.pop_front_slot(Side::Buy, tick);
                }
            }
        }
    }

    FlatOrderBook      book_;
    std::vector<Trade> trades_;
    TradeListener      trade_listener_{nullptr};
};

}