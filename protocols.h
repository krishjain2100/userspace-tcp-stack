#ifndef PROTOCOLS_H
#define PROTOCOLS_H

#include <cstdint> // Provides exact-width integers (uint8_t, uint16_t, uint32_t)

/* 
 * CRITICAL KEYWORD: __attribute__((packed))
 * By default, C++ compilers (like gcc on Ubuntu 22.04) silently add "padding bytes" 
 * between struct variables to align them in memory for faster CPU access.
 * If gcc adds padding to our header, it changes the size of the packet and ruins 
 * the network protocol layout. "packed" forces the compiler to leave the memory exactly 
 * as written, byte-for-byte.
 */
#define PACKED __attribute__((packed))

// IPv4 Header (Exactly 20 bytes)
struct ipv4_header {
    // We combine Version (4 bits) and Internet Header Length (4 bits) into one byte
    // to avoid compiler endianness issues with C++ bitfields.
    uint8_t  version_ihl;   
    
    uint8_t  tos;           // Type of Service (Usually 0)
    uint16_t tot_len;       // Total length of IP datagram (IP Header + TCP Header + Payload)
    
    // T1 Requirement: The identification field must be non-zero.
    uint16_t id;            
    
    uint16_t frag_off;      // Fragment offset (we set this to 'Don't Fragment')
    uint8_t  ttl;           // Time to Live (e.g., 64 hops)
    uint8_t  protocol;      // Next level protocol (6 for TCP)
    
    // T1 Requirement: Build the complete IPv4 header yourself, including its checksum.
    uint16_t check;         
    
    uint32_t saddr;         // Source IP Address
    uint32_t daddr;         // Destination IP Address
} PACKED;

// TCP Header (Exactly 20 bytes base size)
struct tcp_header {
    uint16_t source;        // Source Port
    uint16_t dest;          // Destination Port
    
    // T6 Requirement: Choose a random initial sequence number.
    uint32_t seq;           
    uint32_t ack_seq;       // Acknowledgment Number
    
    // We combine Data Offset (Header size) and Reserved bits into one byte
    uint8_t  doff_res1;     
    
    // TCP Flags (FIN, SYN, RST, PSH, ACK, URG)
    uint8_t  flags;         
    
    // T11 Requirement: Advertise a fixed window of 65535.
    uint16_t window;        
    
    // T2 Requirement: Build the complete TCP header yourself, including its checksum.
    uint16_t check;         
    
    uint16_t urg_ptr;       // Urgent Pointer (Unused, always 0)
} PACKED;

/*
 * The TCP Pseudo-Header
 * This struct is NEVER actually sent over the network!
 * The TCP protocol dictates that to calculate a TCP checksum, you must virtually prepend 
 * these specific IPv4 fields to the TCP header. We use this struct strictly for our 
 * math engine in utils.cpp.
 */
struct tcp_pseudo_header {
    uint32_t saddr;         // Source IP
    uint32_t daddr;         // Destination IP
    uint8_t  reserved;      // Always 0
    uint8_t  protocol;      // Always 6 (TCP)
    uint16_t tcp_length;    // Length of the TCP Header + TCP Options + Data Payload
} PACKED;

#endif // PROTOCOLS_H