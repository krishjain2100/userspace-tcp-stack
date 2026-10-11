#include "../include/utils.h"

uint16_t calculate_checksum(const void* data, size_t length) {
    // Cast the generic data pointer to a 16-bit integer pointer so we can step through 2 bytes at a time.
    const uint16_t* ptr = static_cast<const uint16_t*>(data);
    
    /* 
     * We use a 32-bit integer to hold the sum. 
     * Why? Because when we add two 16-bit numbers, they might overflow. 
     * By using a 32-bit variable, the overflow (the carry) safely spills into the top 16 bits 
     * instead of being lost.
     */
    uint32_t sum = 0;

    // Loop through the buffer, adding every 16-bit chunk to the sum.
    while (length > 1) {
        sum += *ptr++;
        length -= 2;
    }

    // If the data had an odd number of bytes, there is one byte left over.
    if (length == 1) {
        uint16_t last_word = 0;
        // Copy the single remaining byte into the FIRST byte of the 16-bit word.
        // This ensures the zero padding is strictly on the second byte, exactly as RFC 1071 demands.
        *reinterpret_cast<uint8_t*>(&last_word) = *reinterpret_cast<const uint8_t*>(ptr);
        sum += last_word;
    }

    /* 
     * The End-Around Carry!
     * The upper 16 bits of our 32-bit sum contain the overflow.
     * We shift the sum right by 16 bits (sum >> 16) to isolate the carry, 
     * mask the lower 16 bits (sum & 0xFFFF) to isolate the base sum, 
     * and add them together.
     * We do this in a while loop because adding the carry might create a NEW carry!
     */
    while (sum >> 16) {
        sum = (sum & 0xFFFF) + (sum >> 16);
    }

    /* 
     * The One's Complement!
     * We flip all the bits using the bitwise NOT operator (~).
     * Finally, we cast it back to a 16-bit integer to fit perfectly into our header struct.
     */
    return static_cast<uint16_t>(~sum);
}