#pragma once
#include <cstddef>
#include <cstdint>

#include "protocols.h"

// points into the packet buffer, host byte order for the plain fields
struct Segment {
    const ipv4_header* ip = nullptr;
    const tcp_header* tcp = nullptr;
    const uint8_t* payload = nullptr;
    size_t payload_len = 0;

    uint32_t seq = 0;
    uint32_t ack = 0;
    uint16_t window = 0;
    uint8_t flags = 0;
    int mss = -1; // -1 if absent

    bool has(uint8_t wanted) const { return (flags & wanted) == wanted; }
};

bool read_segment(const uint8_t* packet, size_t length, Segment& segment);

bool checksums_valid(const Segment& segment);

// includes the pseudo-header, addresses in network order
uint16_t tcp_checksum(uint32_t src_ip, uint32_t dest_ip, const void* tcp, size_t length);
