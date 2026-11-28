#include "esp32_handler/TransferBudget.h"
#include <cassert>
#include <thread>
#include <vector>
#include <iostream>
int main() {
    usbipdcpp::TransferBudget budget(64, 4);
    assert(budget.reserve(32)); assert(budget.reserve(32));
    assert(!budget.reserve(1)); budget.release(32); assert(budget.reserve(1));
    budget.release(1); budget.release(32);
    for(int i=0;i<4;i++) assert(budget.reserve(0));
    assert(!budget.reserve(0)); for(int i=0;i<4;i++) budget.release(0);
    assert(!budget.reserve(65));
    std::vector<std::thread> threads;
    for(int i=0;i<8;i++) threads.emplace_back([&] { for(int j=0;j<10000;j++) if(budget.reserve(16)) budget.release(16); });
    for(auto &t:threads) t.join();
    assert(budget.reserve(64)); assert(!budget.reserve(1)); budget.release(64);
    std::cout << "transfer budget: bytes, count, zero-length and concurrency passed\n";
}
