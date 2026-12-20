#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include<string_view>
#include <iostream>
#include <system_error>

using namespace std;

// "NASDAQ:AAPL:20261111:CALL:250"
struct ParsedOptionTicker {
    string_view exchange;
    string_view symbol;
    string_view expiry;
    string_view right;
    int32_t strike;

    ParsedOptionTicker(string_view ticker) {
        // ToDo: Add a quick validation for number of ":"
        constexpr size_t num_parts {5};
        array<string_view, num_parts> parts;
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
                parts[i] = ticker.substr(last_pos,  min(colon_pos-last_pos, ticker.length()));
                last_pos = colon_pos + 1;
            }
        }

        string_view raw_strike = parts[4];
        int32_t m_strike {0};
        auto [ptr, ec] = from_chars(raw_strike.data(), raw_strike.data() + raw_strike.size(), m_strike);

        if (ec != errc{}) {
            cout << "conversion from string_view to int failed" << endl;
        }

        exchange = parts[0];
        symbol = parts[1];
        expiry = parts[2];
        right = parts[3];
        strike = m_strike;
    }

    void print(){
        cout << "Exchange: " << exchange  << endl;
        cout << "Symbol: " << symbol << endl;
        cout << "Expiry: " << expiry << endl;
        cout << "Right: " << right << endl;
        cout << "Strike: " << strike << endl;
    }
};

int main() {
    ParsedOptionTicker parsed_option_ticker {"NASDAQ:AAPL:20261111:CALL:250"};
    parsed_option_ticker.print();
    return 1;
}
