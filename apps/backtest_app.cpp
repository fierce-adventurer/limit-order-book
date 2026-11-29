#include "lob/Types.hpp"
#include "lob/Order.hpp"
#include "lob/Trade.hpp"
#include "lob/MatchingEngine.hpp"
#include "lob/MarketGenerator.hpp"
#include "lob/Strategy.hpp"
#include "lob/Portfolio.hpp"
#include <iostream>
#include <iomanip>
#include <queue>
#include <vector>

namespace {
using namespace lob;

void print_currency(double value , int width = 12){
    double display_val = value/ 100.0;
    std::cout << std::fixed << std::setprecision(2) << std::setw(width) << (display_val >= 0 ? " ₹" : "-₹") << std::abs(display_val);
}

void print_tear_sheet(const Portfolio& p, size_t total_market_orders, size_t strategy_orders_count) {
    std::cout << "\n===================================================================\n";
    std::cout << "                 QUANTITATIVE BACKTEST TEAR SHEET                  \n";
    std::cout << "===================================================================\n";
    std::cout << " [1] SIMULATION PARAMETERS\n";
    std::cout << "  - Total Market Events Processed : " << total_market_orders << "\n";
    std::cout << "  - Strategy Orders Submitted     : " << strategy_orders_count << "\n";
    std::cout << "  - Strategy Fills Executed       : " << p.total_trades() << "\n";
    std::cout << "  - Total Volume Traded           : " << p.total_volume() << " shares\n\n";
    std::cout << " [2] CAPITAL & PORTFOLIO RETURNS\n";
    std::cout << "  - Starting Capital              :"; print_currency(10000000.0); std::cout << " (₹100,000.00)\n";
    std::cout << "  - Final Cash Balance            :"; print_currency(p.cash()); std::cout << "\n";
    std::cout << "  - Final Net Asset Value (Equity):"; print_currency(p.equity()); std::cout << "\n";
    std::cout << "  - Total Return (%)              : " << std::fixed << std::setprecision(2) 
              << p.return_pct() << "%\n\n";
    std::cout << " [3] PROFIT & LOSS BREAKDOWN\n";
    std::cout << "  - Realized PnL (Closed Trades)  :"; print_currency(p.realized_pnl()); std::cout << "\n";
    std::cout << "  - Unrealized PnL (Open Position):"; print_currency(p.unrealized_pnl()); std::cout << "\n";
    std::cout << "  - Transaction Costs (5 bps Fee) :"; print_currency(p.total_fees()); std::cout << "\n";
    std::cout << "  - Final Position / Inventory    : " << p.position() << " shares\n";
    if (p.position() != 0) {
        std::cout << "  - Average Entry Price           : ₹" << std::fixed << std::setprecision(2) 
                  << (p.avg_entry_price() / 100.0) << "\n";
    }
    std::cout << "\n";
    std::cout << " [4] RISK METRICS\n";
    std::cout << "  - Peak Historical Equity        :"; print_currency(p.peak_equity()); std::cout << "\n";
    std::cout << "  - Maximum Drawdown              :"; print_currency(p.max_drawdown()); std::cout << "\n";
    double mdd_pct = (p.peak_equity() > 0) ? (p.max_drawdown() / p.peak_equity()) * 100.0 : 0.0;
    std::cout << "  - Maximum Drawdown (%)          : " << std::fixed << std::setprecision(2) << mdd_pct << "%\n";
    std::cout << "===================================================================\n";
    std::cout << " NOTE: Backtested performance is simulated and does not guarantee\n";
    std::cout << " future returns. All market executions simulated in Price-Time FIFO.\n";
    std::cout << "===================================================================\n\n";
}
}

int main(){
    std::cout << "===================================================================\n";
    std::cout << "  INITIALIZING LIMIT ORDER BOOK ENGINE & QUANTITATIVE SIMULATION   \n";
    std::cout << "===================================================================\n";

    MatchingEngine engine;
    MarketGenerator market_gen(10000, 42);
    SmaCrossoverStrategy strategy(5 , 20 , 10 , 10000000.0);

    OrderId next_strategy_order_id = 1000000000;
    size_t strategy_orders_submitted = 0;
    std::unordered_map<OrderId, Side> strategy_order_sides;
    std::queue<Order> pending_strategy_orders;

    engine.set_trade_listener([&](const Trade& t) {
        OrderId strat_id = 0;
        if(t.taker_order_id >= 1000000000){
            strat_id = t.taker_order_id;
        }
        else if(t.maker_order_id >= 1000000000){
            strat_id = t.maker_order_id;
        }

        if(strat_id > 0){
            auto it = strategy_order_sides.find(strat_id);
            if(it != strategy_order_sides.end()){
                strategy.on_order_fill(it->second , t.price , t.quantity);
            }
        }

        auto signal = strategy.on_market_trade(t, next_strategy_order_id);
        if(signal.has_value()){
            strategy_order_sides[signal->id] = signal->side;
            pending_strategy_orders.push(*signal);
            next_strategy_order_id++;
            strategy_orders_submitted++;
        }
    });

    const size_t TOTAL_EVENTS = 10000;
    std::cout << ">>> Running simulation of " << TOTAL_EVENTS << " market order events...\n";

    for(size_t i = 0 ; i < TOTAL_EVENTS; ++i){
        Order market_order = market_gen.next_order();
        engine.submit_order(market_order);

        while(!pending_strategy_orders.empty()){
            Order strat_order = pending_strategy_orders.front();
            pending_strategy_orders.pop();
            engine.submit_order(strat_order);
        }
        
        if(i % 100 == 0){
            auto bb = engine.book().best_bid();
            auto ba = engine.book().best_ask();
            if(bb && ba){
                Price mid = (bb->price + ba->price) / 2;
                strategy.portfolio().update_market_price(mid);
            }
        }
    }

    auto bb = engine.book().best_bid();
    auto ba = engine.book().best_ask();
    if(bb && ba){
        strategy.portfolio().update_market_price((bb-> price + ba->price) / 2);
    }

    print_tear_sheet(strategy.portfolio(), TOTAL_EVENTS, strategy_orders_submitted);

    return 0;
}