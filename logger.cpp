#include "logger.h"
#include <iomanip>
#include <iostream>
#include <arpa/inet.h>

// Instantiate the global logger
Logger packet_logger; 

Logger::Logger() : active(false) {}

Logger::~Logger() {
    if (log_file.is_open()) {
        log_file.close();
    }
}

void Logger::open(const std::string& filename) {
    log_file.open(filename, std::ios::out | std::ios::app);
    if (log_file.is_open()) {
        active = true;
    } else {
        std::cerr << "Failed to open log file: " << filename << "\n";
    }
}

void Logger::log_packet(bool is_send, uint32_t src_ip, uint16_t src_port, 
                        uint32_t dst_ip, uint16_t dst_port,
                        const ipv4_header* ip_hdr, const tcp_header* tcp_hdr, 
                        size_t payload_len, int mss_opt) {
    if (!active) return; // Do nothing if --log was not provided

    // Convert raw 32-bit IPs back to strings for printing
    char src_str[INET_ADDRSTRLEN];
    char dst_str[INET_ADDRSTRLEN];
    inet_ntop(AF_INET, &src_ip, src_str, INET_ADDRSTRLEN);
    inet_ntop(AF_INET, &dst_ip, dst_str, INET_ADDRSTRLEN);

    // Section 2.6 strict formatting: single spaces, specific types
    log_file << (is_send ? "SEND" : "RECV") << " "
             << src_str << ":" << src_port << " > " 
             << dst_str << ":" << dst_port << " "
             << "ttl=" << (int)ip_hdr->ttl << " "
             << "id=" << ntohs(ip_hdr->id) << " "
             << "seq=" << ntohl(tcp_hdr->seq) << " "
             << "ack=" << ntohl(tcp_hdr->ack_seq) << " "
             // Format flags as 0x followed by two lowercase hex digits
             << "flags=0x" << std::hex << std::setfill('0') << std::setw(2) << (int)tcp_hdr->flags << std::dec << " "
             << "win=" << ntohs(tcp_hdr->window) << " "
             << "len=" << payload_len << " "
             << "mss=";
             
    // Handle the MSS value or print '-' if absent[cite: 6]
    if (mss_opt >= 0) {
        log_file << mss_opt;
    } else {
        log_file << "-";
    }
    
    log_file << "\n";
    
    // Requirement 2.6: Flush the log after every line[cite: 6]
    log_file.flush(); 
}