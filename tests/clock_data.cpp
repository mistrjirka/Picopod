#include "../lorawatch/watch/setup/clock_data.h"
#include <cassert>
using namespace watchclock;
int main() {
    Date d;
    uint8_t bytes[] = {0,0,0x59,0x58,0x23,0x29,4,0x02,0x24};
    assert(decode(bytes,d) == State::Valid);
    assert(d.year==2024 && d.month==2 && d.day==29 && d.hour==23 && d.minute==58 && d.second==59);
    bytes[8] = 0x25;
    assert(decode(bytes,d) == State::Invalid && d.year==2024);
    bytes[5] = 0x28;
    bytes[2] |= 0x80;
    assert(decode(bytes,d) == State::LowPower);
    bytes[2] = 0;
    bytes[0] = 0x20;
    assert(decode(bytes,d) == State::Stopped);
    bytes[0] = 0;
    for (unsigned v=0; v<256; ++v) {
        bytes[2] = v;
        assert((decode(bytes,d) == State::Valid) == (v<0x60 && (v&15)<=9));
    }
    bytes[2] = 0;
    bytes[4] = 0x24;
    assert(decode(bytes,d) == State::Invalid);
    bytes[4] = 0;
    bytes[7] = 0x82;
    assert(decode(bytes,d) == State::Invalid);
}
