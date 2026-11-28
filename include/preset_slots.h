#pragma once

#include <stddef.h>
#include <stdint.h>

namespace preset_slots {

struct Slot {
    char id[40];
    char name[24];
    char country[16];
    char url[384];
    uint16_t bitrate;
    bool occupied;
};

class Table {
public:
    static constexpr uint8_t capacity = 9;

    // Each string must fit including its terminator. Failure leaves the slot intact.
    bool set(uint8_t idx, const char* id, const char* name, const char* country,
             const char* url, uint16_t bitrate) {
        Slot slot{};
        if (idx >= capacity || !copyField(slot.id, id) || !copyField(slot.name, name)
            || !copyField(slot.country, country) || !copyField(slot.url, url)) return false;
        slot.bitrate = bitrate;
        slot.occupied = true;
        slots_[idx] = slot;
        return true;
    }

    // Check occupied on an in-range slot. An out-of-range index returns nullptr.
    const Slot* get(uint8_t idx) const { return idx < capacity ? &slots_[idx] : nullptr; }

    bool clear(uint8_t idx) {
        if (idx >= capacity) return false;
        slots_[idx] = {};
        return true;
    }

    // Occupied rows are index, ID, name, country, URL and bitrate, separated
    // by tabs and terminated by a newline. Text escapes '%' and bytes outside
    // printable ASCII as %HH. Returns bytes excluding the required NUL.
    // Pass nullptr to measure. On insufficient capacity, returns 0 and writes
    // an empty string if there is room for the NUL.
    size_t serialize(char* out, size_t cap) const {
        size_t length = 0;
        const auto put = [&](char c) {
            if (out && length < cap) out[length] = c;
            ++length;
        };
        const auto field = [&](const char* value) {
            static constexpr char hex[] = "0123456789ABCDEF";
            for (; *value; ++value) {
                const auto byte = static_cast<unsigned char>(*value);
                if (byte < ' ' || byte > '~' || byte == '%') {
                    put('%');
                    put(hex[byte >> 4]);
                    put(hex[byte & 15]);
                } else {
                    put(*value);
                }
            }
            put('\t');
        };
        for (uint8_t idx = 0; idx < capacity; ++idx) {
            const Slot& slot = slots_[idx];
            if (!slot.occupied) continue;
            put(static_cast<char>('0' + idx));
            put('\t');
            field(slot.id);
            field(slot.name);
            field(slot.country);
            field(slot.url);
            unsigned bitrate = slot.bitrate;
            char digits[5];
            size_t digitCount = 0;
            do {
                digits[digitCount++] = static_cast<char>('0' + bitrate % 10);
                bitrate /= 10;
            } while (bitrate);
            while (digitCount) put(digits[--digitCount]);
            put('\n');
        }
        if (out) {
            if (length >= cap) {
                if (cap) out[0] = '\0';
                return 0;
            }
            out[length] = '\0';
        }
        return length;
    }

    // An empty string clears the table. Malformed input leaves it intact.
    bool deserialize(const char* in) {
        if (!in) return false;
        Table loaded;
        while (*in) {
            if (*in < '0' || *in >= '0' + capacity || in[1] != '\t') return false;
            Slot& slot = loaded.slots_[*in - '0'];
            in += 2;
            if (slot.occupied || !readField(in, slot.id) || !readField(in, slot.name)
                || !readField(in, slot.country) || !readField(in, slot.url)) return false;
            if (*in < '0' || *in > '9') return false;
            uint32_t bitrate = 0;
            do {
                bitrate = bitrate * 10 + (*in++ - '0');
                if (bitrate > UINT16_MAX) return false;
            } while (*in >= '0' && *in <= '9');
            if (*in && *in++ != '\n') return false;
            slot.bitrate = static_cast<uint16_t>(bitrate);
            slot.occupied = true;
        }
        *this = loaded;
        return true;
    }

private:
    Slot slots_[capacity]{};

    template<size_t Size>
    static bool copyField(char (&out)[Size], const char* value) {
        if (!value) return false;
        for (size_t i = 0; i < Size; ++i) {
            out[i] = value[i];
            if (!out[i]) return true;
        }
        return false;
    }

    static int hexDigit(char c) {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        return -1;
    }

    template<size_t Size>
    static bool readField(const char*& in, char (&out)[Size]) {
        size_t length = 0;
        while (*in != '\t') {
            if (*in < ' ' || *in > '~' || length == Size - 1) return false;
            char c = *in++;
            if (c == '%') {
                const int high = hexDigit(*in);
                if (high < 0) return false;
                const int low = hexDigit(*++in);
                if (low < 0 || (high == 0 && low == 0)) return false;
                c = static_cast<char>(high * 16 + low);
                ++in;
            }
            out[length++] = c;
        }
        out[length] = '\0';
        ++in;
        return true;
    }
};

}
