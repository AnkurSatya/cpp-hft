#pragma once

#include <array>
#include <charconv>
#include <cstdint>
#include <cstring>
#include <optional>
#include<string_view>
#include <iostream>
#include <system_error>
#include <format>
#include <typeinfo>


enum class Exchange: uint8_t {
    NASDAQ, // 0
    NYSE, // 1
    CBOE // 2
};

inline std::optional<Exchange> parse_exchange(std::string_view sv) {
    if (sv == "NASDAQ") {return Exchange::NASDAQ;}
    if (sv == "NYSE") {return Exchange::NYSE;}
    if (sv == "CBOE") {return Exchange::CBOE;}
    return std::nullopt;
}

inline constexpr std::string_view to_string(Exchange e){
    switch (e) {
        case Exchange::NASDAQ: return "NASDAQ";
        case Exchange::NYSE: return "NYSE";
        case Exchange::CBOE: return "CBOE";
    }
    return "UNKNOWN";
}

enum class Right: uint8_t {
    CALL, // 0
    PUT // 1
};

inline std::optional<Right> parse_right(std::string_view sv) {
    if (sv == "CALL") {return Right::CALL;}
    if (sv == "PUT") {return Right::PUT;}
    return std::nullopt;
}

inline constexpr std::string_view to_string(Right r){
    switch (r) {
        case Right::CALL: return "CALL";
        case Right::PUT: return "PUT";
    }
    return "UNKNOWN";
}

template<typename T>
std::optional<T> parse_numeric(std::string_view sv) {
    T parsed {};
    auto [ptr, ec] = std::from_chars(sv.data(), sv.data() + sv.size(), parsed);
    if (ec != std::errc{}) {
        std::cout << std::format("Failed to parse {} as: {}\n", sv, typeid(T).name());
        return std::nullopt;
    }
    // from_chars stops at the first non-digit, so "2026x" would parse as 2026.
    // Reject the input unless every character was consumed.
    if (ptr != sv.data() + sv.size()) {
        std::cout << std::format("Unexpected characters in {} after parsing as: {}\n", sv, typeid(T).name());
        return std::nullopt;
    }
    return parsed;
}


// "NASDAQ:AAPL:20261111:CALL:252500"
struct alignas(32) ParsedOptionTicker {
    Exchange exchange;
    std::array<char,8> symbol {}; // Fixed width, padded with '\0'
    int32_t expiry;
    Right right;
    int64_t strike;


    ParsedOptionTicker(std::string_view ticker) {
        // ToDo: Add a quick validation for number of ":"
        constexpr size_t num_parts {5};
        std::array<std::string_view, num_parts> parts;
        size_t colon_pos{0}, last_pos{0};
        for (size_t i = 0; i < num_parts; ++i) {
            colon_pos = ticker.find(":", last_pos);
            // Don't assign colon_pos + 1 to last_pos without checking its value
            // since colon_pos + 1 overflows when colon_pos == npos and then
            // it wraps around 0.
            if (colon_pos == std::string_view::npos) {
                parts[i] = ticker.substr(last_pos);
                last_pos = ticker.size() + 1;
            }
            else {
                parts[i] = ticker.substr(last_pos, std::min(colon_pos-last_pos, ticker.length()));
                last_pos = colon_pos + 1;
            }
        }

        // Exchange parsing
        auto parsed_exchange = parse_exchange(parts[0]);
        if (parsed_exchange.has_value()) {
            exchange = parsed_exchange.value();
        }
        else {
            std::cout << std::format("Failed to parse exchange: {}\n", parts[0]);
            return;
        }

        // Symbol parsing
        if (parts[1].length() <= 8) {
            std::memcpy(symbol.data(), parts[1].data(), std::min(parts[1].size(), symbol.size()));
        }
        else{
            std::cout << std::format("Symbol is longer than 8 chars: {}. Parsing failed \n", parts[1]);
            return;
        }

        // Expiry parsing
        auto parsed_expiry = parse_numeric<int32_t>(parts[2]);
        if (parsed_expiry.has_value()) {
            expiry = parsed_expiry.value();
        }
        else {
            std::cout << std::format("Failed to parse expiry: {}\n", parts[2]);
            return;
        }

        // Right parsing
        auto parsed_right = parse_right(parts[3]);
        if (parsed_right.has_value()) {
            right = parsed_right.value();
        }
        else {
            std::cout << std::format("Failed to parse right: {}\n", parts[3]);
            return;
        }

        // Strike parsing
        auto parsed_strike = parse_numeric<int64_t>(parts[4]);
        if (parsed_strike.has_value()) {
            strike = parsed_strike.value();
        }
        else {
            std::cout << std::format("Failed to parse strike: {}\n", parts[4]);
            return;
        }
    }

    void print() const {
        std::string_view symbol_sv {symbol.data(), strnlen(symbol.data(), symbol.size())};
        std::cout << std::format("Exchange: {}\n", to_string(exchange));
        std::cout << std::format("Symbol: {}\n", symbol_sv);
        std::cout << std::format("Expiry: {}\n", expiry);
        std::cout << std::format("Right: {}\n", to_string(right));
        std::cout << std::format("Strike: {}\n", strike);
    }
};
