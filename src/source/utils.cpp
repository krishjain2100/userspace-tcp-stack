#include "../include/utils.h"

uint16_t calculate_checksum(const void* data, size_t length) {
    const uint16_t* ptr = static_cast<const uint16_t*>(data);

    uint32_t sum = 0;

    while (length > 1) {
        sum += *ptr++;
        length -= 2;
    }

    if (length == 1) {
        uint16_t last_word = 0;
        *reinterpret_cast<uint8_t*>(&last_word) = *reinterpret_cast<const uint8_t*>(ptr);
        sum += last_word;
    }

    // fold the carries back in
    while (sum >> 16) {
        sum = (sum & 0xFFFF) + (sum >> 16);
    }

    return static_cast<uint16_t>(~sum);
}
