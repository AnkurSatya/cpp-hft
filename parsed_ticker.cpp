#include "parsed_ticker.h"

using namespace std;

int main() {
    ParsedOptionTicker parsed_option_ticker {"NASDAQ:AAPL:20261111:CALL:252500"};
    parsed_option_ticker.print();
    cout << sizeof(parsed_option_ticker) << endl;
    return 1;
}
