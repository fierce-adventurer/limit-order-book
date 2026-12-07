#pragma once
#include "Types.hpp"
#include "Order.hpp"
#include "OrderBook.hpp"
#include <array>
#include <bit>
#include <cassert>
#include <cstdint>
#include <optional>
#include <vector>

namespace lob {

struct alignas(64) OrderSlot {
    Order         order{};          
    std::int32_t  prev{-1};         
    std::int32_t  next{-1};        
    std::uint32_t level_idx{0};     
    bool          in_use{false};
};

static_assert(sizeof(OrderSlot) == 64 , "OrderSlot must be exactly 64 bytes!");
static_assert(alignof(OrderSlot) == 64, "OrderSlot must be 64-byte aligned!");

struct FlatPriceLevel {
    std::int32_t  head{-1};
    std::int32_t  tail{-1};
    Quantity      total_volume{0};
    std::uint32_t order_count{0};
    [[nodiscard]] bool empty() const noexcept { return order_count == 0; }
};

class FlatOrderBook {
public:
    static constexpr std::size_t MAX_TICKS     = 32768;
    static constexpr std::size_t BITMAP_WORDS  = MAX_TICKS / 64; 
    static constexpr std::size_t DEFAULT_POOL  = 262144;
    static constexpr std::size_t HASH_CAPACITY = 1 << 20;        
    static constexpr std::size_t HASH_MASK     = HASH_CAPACITY - 1;
    
    struct HashEntry {
        OrderId      id{0};
        std::int32_t slot_idx{-1};
    };

    explicit FlatOrderBook(std::size_t pool_capacity = DEFAULT_POOL)
        : slots_(pool_capacity),
          bids_(MAX_TICKS),
          asks_(MAX_TICKS),
          id_table_(HASH_CAPACITY) {
        bid_bitmap_.fill(0);
        ask_bitmap_.fill(0);

        for (std::size_t i = 0; i + 1 < pool_capacity; ++i) {
            slots_[i].next = static_cast<std::int32_t>(i + 1);
        }
        if (pool_capacity > 0) {
            slots_[pool_capacity - 1].next = -1;
            free_head_ = 0;
        }
    }

    bool add_order(const Order& order) noexcept {
        if (order.price >= MAX_TICKS || order.open_quantity == 0) {
            return false;
        }
        if (hash_find(order.id) >= 0) {
            return false; 
        }

        std::int32_t slot_idx = allocate_slot();
        if (slot_idx < 0) return false; 

        OrderSlot& slot = slots_[slot_idx];
        slot.order = order;
        slot.level_idx = static_cast<std::uint32_t>(order.price);
        slot.prev = -1;
        slot.next = -1;

        std::uint32_t tick = slot.level_idx;
        if (order.side == Side::Buy) {
            push_to_level(bids_[tick], slot_idx, order.open_quantity);
            bid_bitmap_[tick >> 6] |= (1ULL << (tick & 63));
            if (static_cast<std::int32_t>(tick) > best_bid_idx_) {
                best_bid_idx_ = static_cast<std::int32_t>(tick);
            }
        } else {
            push_to_level(asks_[tick], slot_idx, order.open_quantity);
            ask_bitmap_[tick >> 6] |= (1ULL << (tick & 63));
            if (static_cast<std::int32_t>(tick) < best_ask_idx_) {
                best_ask_idx_ = static_cast<std::int32_t>(tick);
            }
        }

        hash_insert(order.id, slot_idx);
        ++total_orders_;
        return true;
    }

    bool cancel_order(OrderId id) noexcept {
        std::int32_t slot_idx = hash_find(id);
        if (slot_idx < 0) return false;
        remove_slot(slot_idx);
        return true;
    }

    bool modify_order(OrderId id, Quantity new_quantity, Price new_price) noexcept {
        std::int32_t slot_idx = hash_find(id);
        if (slot_idx < 0 || new_quantity == 0 || new_price >= MAX_TICKS) {
            return false;
        }
        OrderSlot& slot = slots_[slot_idx];
        Quantity old_qty = slot.order.open_quantity;
        Price old_price = slot.order.price;
        Side side = slot.order.side;
        if (new_price == old_price && new_quantity <= old_qty) {
            Quantity diff = old_qty - new_quantity;
            slot.order.open_quantity = new_quantity;
            if (side == Side::Buy) {
                bids_[slot.level_idx].total_volume -= diff;
            } else {
                asks_[slot.level_idx].total_volume -= diff;
            }
            return true;
        }
        remove_slot(slot_idx);
        Order updated{id, new_price, new_quantity, side};
        return add_order(updated);
    }

    [[nodiscard]] std::optional<LevelInfo> best_bid() const noexcept {
        if (best_bid_idx_ < 0) return std::nullopt;
        const auto& lvl = bids_[best_bid_idx_];
        return LevelInfo{static_cast<Price>(best_bid_idx_), lvl.total_volume, lvl.order_count};
    }
    [[nodiscard]] std::optional<LevelInfo> best_ask() const noexcept {
        if (best_ask_idx_ >= static_cast<std::int32_t>(MAX_TICKS)) return std::nullopt;
        const auto& lvl = asks_[best_ask_idx_];
        return LevelInfo{static_cast<Price>(best_ask_idx_), lvl.total_volume, lvl.order_count};
    }
    [[nodiscard]] std::size_t total_orders() const noexcept { return total_orders_; }
    [[nodiscard]] bool empty() const noexcept { return total_orders_ == 0; }
    [[nodiscard]] std::int32_t best_bid_idx() const noexcept { return best_bid_idx_; }
    [[nodiscard]] std::int32_t best_ask_idx() const noexcept { return best_ask_idx_; }
    [[nodiscard]] FlatPriceLevel& bid_level(std::uint32_t idx) noexcept { return bids_[idx]; }
    [[nodiscard]] FlatPriceLevel& ask_level(std::uint32_t idx) noexcept { return asks_[idx]; }
    [[nodiscard]] OrderSlot& slot(std::int32_t idx) noexcept { return slots_[idx]; }
    [[nodiscard]] std::int32_t find_slot(OrderId id) const noexcept { return hash_find(id); }
    void pop_front_slot(Side side, std::uint32_t tick) noexcept {
        FlatPriceLevel& lvl = (side == Side::Buy) ? bids_[tick] : asks_[tick];
        std::int32_t head_idx = lvl.head;
        assert(head_idx >= 0);
        OrderId id = slots_[head_idx].order.id;
        unlink_slot(lvl, head_idx);
        hash_erase(id);
        free_slot(head_idx);
        --total_orders_;
        if (lvl.empty()) {
            on_level_emptied(side, tick);
        }
    }
    void reduce_level_volume(Side side, std::uint32_t tick, Quantity qty) noexcept {
        FlatPriceLevel& lvl = (side == Side::Buy) ? bids_[tick] : asks_[tick];
        lvl.total_volume -= qty;
    }

private:
    static std::size_t hash_id(OrderId id) noexcept {
        std::uint64_t x = id;
        x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
        x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
        x = x ^ (x >> 31);
        return static_cast<std::size_t>(x) & HASH_MASK;
    }

    std::int32_t hash_find(OrderId id) const noexcept {
        std::size_t pos = hash_id(id);
        for (std::size_t step = 0; step < HASH_CAPACITY; ++step) {
            const HashEntry& e = id_table_[pos];
            if (e.slot_idx == -1) return -1;               
            if (e.slot_idx >= 0 && e.id == id) return e.slot_idx; 
            pos = (pos + 1) & HASH_MASK;                   
        }
        return -1;
    }

    void hash_insert(OrderId id, std::int32_t slot_idx) noexcept {
        std::size_t pos = hash_id(id);
        std::size_t first_tombstone = HASH_CAPACITY;
        for (std::size_t step = 0; step < HASH_CAPACITY; ++step) {
            HashEntry& e = id_table_[pos];
            if (e.slot_idx == -1) {
                std::size_t target = (first_tombstone < HASH_CAPACITY) ? first_tombstone : pos;
                id_table_[target] = HashEntry{id, slot_idx};
                return;
            }
            if (e.slot_idx == -2 && first_tombstone == HASH_CAPACITY) {
                first_tombstone = pos; 
            }
            pos = (pos + 1) & HASH_MASK;
        }
    }

    void hash_erase(OrderId id) noexcept {
        std::size_t pos = hash_id(id);
        for (std::size_t step = 0; step < HASH_CAPACITY; ++step) {
            HashEntry& e = id_table_[pos];
            if (e.slot_idx == -1) return;
            if (e.slot_idx >= 0 && e.id == id) {
                e.slot_idx = -2; 
                return;
            }
            pos = (pos + 1) & HASH_MASK;
        }
    }

    std::int32_t allocate_slot() noexcept {
        if (free_head_ < 0) return -1;
        std::int32_t idx = free_head_;
        free_head_ = slots_[idx].next;
        slots_[idx].in_use = true;
        return idx;
    }
    void free_slot(std::int32_t idx) noexcept {
        slots_[idx].in_use = false;
        slots_[idx].next = free_head_;
        free_head_ = idx;
    }

    void push_to_level(FlatPriceLevel& lvl, std::int32_t slot_idx, Quantity qty) noexcept {
        slots_[slot_idx].prev = lvl.tail;
        slots_[slot_idx].next = -1;
        if (lvl.tail >= 0) {
            slots_[lvl.tail].next = slot_idx;
        } else {
            lvl.head = slot_idx;
        }
        lvl.tail = slot_idx;
        lvl.total_volume += qty;
        ++lvl.order_count;
    }

    void unlink_slot(FlatPriceLevel& lvl, std::int32_t slot_idx) noexcept {
        OrderSlot& slot = slots_[slot_idx];
        if (slot.prev >= 0) {
            slots_[slot.prev].next = slot.next;
        } else {
            lvl.head = slot.next;
        }
        if (slot.next >= 0) {
            slots_[slot.next].prev = slot.prev;
        } else {
            lvl.tail = slot.prev;
        }
        lvl.total_volume -= slot.order.open_quantity;
        --lvl.order_count;
    }

    void remove_slot(std::int32_t slot_idx) noexcept {
        OrderSlot& slot = slots_[slot_idx];
        Side side = slot.order.side;
        std::uint32_t tick = slot.level_idx;
        OrderId id = slot.order.id;
        FlatPriceLevel& lvl = (side == Side::Buy) ? bids_[tick] : asks_[tick];
        unlink_slot(lvl, slot_idx);
        hash_erase(id);
        free_slot(slot_idx);
        --total_orders_;
        if (lvl.empty()) {
            on_level_emptied(side, tick);
        }
    }

    void on_level_emptied(Side side, std::uint32_t tick) noexcept {
        if (side == Side::Buy) {
            bid_bitmap_[tick >> 6] &= ~(1ULL << (tick & 63));
            if (static_cast<std::int32_t>(tick) == best_bid_idx_) {
                update_best_bid_after_empty();
            }
        } else {
            ask_bitmap_[tick >> 6] &= ~(1ULL << (tick & 63));
            if (static_cast<std::int32_t>(tick) == best_ask_idx_) {
                update_best_ask_after_empty();
            }
        }
    }

    void update_best_bid_after_empty() noexcept {
        std::int32_t w = best_bid_idx_ >> 6;
        while (w >= 0 && bid_bitmap_[w] == 0) {
            --w;
        }
        if (w < 0) {
            best_bid_idx_ = -1;
        } else {
            int highest_bit = 63 - std::countl_zero(bid_bitmap_[w]);
            best_bid_idx_ = (w << 6) + highest_bit;
        }
    }

    void update_best_ask_after_empty() noexcept {
        std::size_t w = static_cast<std::size_t>(best_ask_idx_) >> 6;
        while (w < BITMAP_WORDS && ask_bitmap_[w] == 0) {
            ++w;
        }
        if (w >= BITMAP_WORDS) {
            best_ask_idx_ = static_cast<std::int32_t>(MAX_TICKS);
        } else {
            int lowest_bit = std::countr_zero(ask_bitmap_[w]);
            best_ask_idx_ = static_cast<std::int32_t>((w << 6) + lowest_bit);
        }
    }
    std::vector<OrderSlot>                  slots_;
    std::vector<FlatPriceLevel>             bids_;
    std::vector<FlatPriceLevel>             asks_;
    std::array<std::uint64_t, BITMAP_WORDS> bid_bitmap_{};
    std::array<std::uint64_t, BITMAP_WORDS> ask_bitmap_{};
    std::vector<HashEntry>                  id_table_;
    std::int32_t free_head_{-1};
    std::int32_t best_bid_idx_{-1};
    std::int32_t best_ask_idx_{static_cast<std::int32_t>(MAX_TICKS)};
    std::size_t  total_orders_{0};
};
} 
