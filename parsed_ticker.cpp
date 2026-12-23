#include "parsed_ticker.h"

int main() {
    ParsedOptionTicker parsed_option_ticker {"NASDAQ:AAPL:20261111:CALL:252500"};
    parsed_option_ticker.print();
    return 1;
}
