#pragma once
#include <cstdint>

#define PACKED __attribute__((packed))

constexpr uint8_t FLAG_FIN = 0x01;
constexpr uint8_t FLAG_SYN = 0x02;
constexpr uint8_t FLAG_RST = 0x04;
constexpr uint8_t FLAG_PSH = 0x08;
constexpr uint8_t FLAG_ACK = 0x10;
constexpr uint8_t FLAG_MASK = 0x3F; // ignore ECN bits

constexpr uint16_t IP_DONT_FRAGMENT = 0x4000;
constexpr uint16_t LOCAL_MSS = 1460;
constexpr uint16_t RECEIVE_WINDOW = 65535;

struct ipv4_header {
    // version + header length
    uint8_t version_ihl;

    uint8_t tos;
    uint16_t tot_len;

    uint16_t id;

    uint16_t frag_off;
    uint8_t ttl;
    uint8_t protocol;

    uint16_t check;

    uint32_t saddr;
    uint32_t daddr;
} PACKED;

struct tcp_header {
    uint16_t source;
    uint16_t dest;

    uint32_t seq;
    uint32_t ack_seq;

    // header length + reserved
    uint8_t doff_res1;

    uint8_t flags;

    uint16_t window;

    uint16_t check;

    uint16_t urg_ptr;
} PACKED;

// only used for the checksum, never sent
struct tcp_pseudo_header {
    uint32_t saddr;
    uint32_t daddr;
    uint8_t reserved;
    uint8_t protocol;
    uint16_t tcp_length;
} PACKED;
