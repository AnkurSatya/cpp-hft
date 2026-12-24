#include "parsed_ticker.h"
#include <cassert>
#include <cstddef>
#include <cstring>
#include <memory>
#include <expected>
#include <system_error>

using namespace std;

class Arena {
    private:
        size_t capacity;
        byte* free_head;
        // ToDo: new[] only guarantees 16-byte alignment; make the first slot alignof(ParsedOptionTicker) (32) aligned.
        unique_ptr<byte[]> arena;
    public:
        Arena(size_t m_capacity):
        capacity {m_capacity},
        arena{make_unique_for_overwrite<byte[]>(m_capacity)}
        {
            free_head = &arena[0];
        }

        expected<void, errc> allocate(ParsedOptionTicker* parsed_option_ticker){
            size_t allocate_object_size = sizeof(*parsed_option_ticker);
            if (free_head + allocate_object_size > arena.get() + capacity ) {
                return unexpected(errc::not_enough_memory);
            }

            memcpy(free_head, parsed_option_ticker, allocate_object_size);
            free_head += allocate_object_size;
            return {};
        };
        void deallocate(){};
};

int main() {
    Arena arena {100};
    ParsedOptionTicker parsed_option_ticker {"NASDAQ:AAPL:20261111:CALL:252500"};
    expected<void, errc> res = arena.allocate(&parsed_option_ticker);
    if (!res) {
        cout << make_error_code(res.error()).message() << endl;
    }
    return 1;
}
