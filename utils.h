#ifndef UTILS_H
#define UTILS_H

#include <cstdint>
#include <cstddef> // For size_t

/*
 * Calculates the standard Internet Checksum.
 * We pass the data as a generic void pointer so it can accept an IPv4 header, 
 * a TCP header, or a raw memory buffer without complaining about types.
 */
uint16_t calculate_checksum(const void* data, size_t length);

#endif // UTILS_H