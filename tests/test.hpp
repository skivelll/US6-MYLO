#pragma once
#include <iostream>
#include <stdexcept>
#include <string>

#define CHECK(condition) do { if (!(condition)) throw std::runtime_error( \
    std::string(__FILE__) + ":" + std::to_string(__LINE__) + " " #condition); } while (false)

template <class Function> void test(const char* name, Function function) {
    function();
    std::cout << "PASS " << name << '\n';
}
