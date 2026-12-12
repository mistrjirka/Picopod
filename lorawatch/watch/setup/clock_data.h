#pragma once
#include <stdint.h>

// The PCF8563 holds local wall time. Never use a low-voltage timestamp.
namespace watchclock {
struct Date {
    int year = 2026, month = 1, day = 1, hour = 0, minute = 0, second = 0;
    int days() const {
        static const uint8_t length[] = {31,28,31,30,31,30,31,31,30,31,30,31};
        if (month < 1 || month > 12) return 0;
        return length[month-1] + (month == 2 && year % 4 == 0);
    }
    bool valid() const {
        return year >= 2001 && year <= 2099 && day > 0 && day <= days() &&
               hour >= 0 && hour < 24 && minute >= 0 && minute < 60 &&
               second >= 0 && second < 60;
    }
};
enum class State { Valid, IoError, LowPower, Stopped, Invalid };
inline const char *description(State s) {
    switch (s) {
    case State::Valid: return "OK";
    case State::IoError: return "I2C error";
    case State::LowPower: return "Lost power";
    case State::Stopped: return "Stopped";
    default: return "Set clock";
    }
}
inline int decimal(uint8_t b) {
    if ((b & 15) > 9 || (b >> 4) > 9) return -1;
    return (b >> 4) * 10 + (b & 15);
}
// One coherent read of registers 0x00..0x08. Follow SensorLib century convention.
inline State decode(const uint8_t *r, Date &out) {
    if (r[2] & 0x80) return State::LowPower;
    if (r[0] & 0x20) return State::Stopped;
    if (r[7] & 0x80) return State::Invalid;
    Date d;
    d.second = decimal(r[2] & 0x7f);
    d.minute = decimal(r[3] & 0x7f);
    d.hour = decimal(r[4] & 0x3f);
    d.day = decimal(r[5] & 0x3f);
    d.month = decimal(r[7] & 0x1f);
    d.year = 2000 + decimal(r[8]);
    if (!d.valid()) return State::Invalid;
    out = d;
    return State::Valid;
}
}
