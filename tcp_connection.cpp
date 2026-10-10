#include "tcp_connection.h"
#include "utils.h"
#include <iostream>
#include <cstring>
#include <arpa/inet.h>
#include "logger.h"
#include <random>


// Internal helper to generate a random 32-bit Initial Sequence Number (Requirement T6)
uint32_t TcpConnection::generate_isn() {
    std::random_device rd;
    std::mt19937 gen(rd());
    std::uniform_int_distribution<uint32_t> dis(0, 0xFFFFFFFF);
    return dis(gen);
}

// Constructor
TcpConnection::TcpConnection(RawSocket& sock, const std::string& s_ip, uint16_t s_port, 
                             const std::string& d_ip, uint16_t d_port)
    : socket(sock), state(TcpState::CLOSED), 
      src_ip_str(s_ip), src_port(s_port), 
      dest_ip_str(d_ip), dest_port(d_port),
      peer_mss(1460) {
    
    inet_pton(AF_INET, src_ip_str.c_str(), &src_ip_raw);
    inet_pton(AF_INET, dest_ip_str.c_str(), &dest_ip_raw);

    seq_num = generate_isn();
    ack_num = 0;
    ip_id = generate_isn() & 0xFFFF; 
}

void TcpConnection::connect() {
    state = TcpState::SYN_SENT;
    handshake_start_time = std::chrono::steady_clock::now();
    build_and_send_packet(0x02); 
}

void TcpConnection::listen() {
    state = TcpState::LISTEN;
}

void TcpConnection::disconnect() {
    if (state == TcpState::ESTABLISHED) {
        disconnect_pending = true;
        
        // If the buffer is already empty, tear down immediately
        if (send_buf.is_done()) {
            seq_num = send_buf.get_send_nxt();
            ack_num = recv_buf.get_ack_num();
            state = TcpState::FIN_WAIT_1;
            std::cerr << "Buffer empty. Initiating teardown. Sending FIN...\n";
            build_and_send_packet(0x11);
            handshake_start_time = std::chrono::steady_clock::now();
        } else {
            std::cerr << "Disconnect requested, but data is still in flight. Waiting...\n";
        }
    }
}

// --- Application Interface ---

void TcpConnection::send_data(const uint8_t* data, size_t len) {
    send_buf.enqueue_data(data, len);
    flush_send_buffer();
}

std::vector<uint8_t> TcpConnection::receive_data() {
    return recv_buf.pull_ready_data();
}

void TcpConnection::flush_send_buffer() {
    if (state != TcpState::ESTABLISHED) return;
    
    auto packets = send_buf.get_packets_to_send();
    for (const auto& pkt : packets) {
        // Send data with PSH (0x08) | ACK (0x10) = 0x18
        build_and_send_packet_explicit(0x18, pkt.seq, recv_buf.get_ack_num(), pkt.payload.data(), pkt.payload.size());
    }
}

// --- Network Interface ---

void TcpConnection::parse_packet(const uint8_t* buffer, size_t length) {
    // 1. Absolute Minimum Packet Size (20 IP + 20 TCP = 40 bytes)
    if (length < 40) return; 

    const ipv4_header* ip_hdr = reinterpret_cast<const ipv4_header*>(buffer);
    
    // 2. IP Header Validation (IHL must be >= 5, Version must be 4)
    if ((ip_hdr->version_ihl >> 4) != 4) return; // Must be IPv4
    int ip_header_len = (ip_hdr->version_ihl & 0x0F) * 4;
    if (ip_header_len < 20 || ip_header_len > length) return; // Malformed IHL
    if (ip_hdr->protocol != 6) return; // Must be TCP

    // 3. IP Total Length Validation
    uint16_t actual_ip_len = ntohs(ip_hdr->tot_len);
    // Packet claims to be bigger than what we received OR smaller than headers
    if (actual_ip_len > length || actual_ip_len < ip_header_len + 20) return; 

    // ==========================================
    // T5 REQUIREMENT: 4-Tuple Connection Filtering
    // ==========================================
    const tcp_header* tcp_hdr = reinterpret_cast<const tcp_header*>(buffer + ip_header_len);
    
    if (state == TcpState::LISTEN) {
        if (tcp_hdr->dest != htons(src_port)) return; 
        // BUG 7 FIX: In LISTEN, aggressively drop anything that isn't a pure SYN before it logs
        if (tcp_hdr->flags != 0x02) return;
    } else {
        if (ip_hdr->saddr != dest_ip_raw || ip_hdr->daddr != src_ip_raw ||
            tcp_hdr->source != htons(dest_port) || tcp_hdr->dest != htons(src_port)) {
            return; 
        }
    }

    // 4. Strict IP Checksum (ONLY accept 0, remove 0xFFFF)
    if (calculate_checksum(buffer, ip_header_len) != 0) return; 

    // 5. TCP Header Validation (Data Offset DOFF)
    int tcp_segment_len = actual_ip_len - ip_header_len;
    int tcp_header_len = (tcp_hdr->doff_res1 >> 4) * 4;
    
    // DOFF must be >= 20 (5 words) and cannot exceed the actual segment length
    if (tcp_header_len < 20 || tcp_header_len > tcp_segment_len) return;

    // 6. Strict TCP Checksum (ONLY accept 0)
    tcp_pseudo_header pseudo;
    pseudo.saddr = ip_hdr->saddr;
    pseudo.daddr = ip_hdr->daddr;
    pseudo.reserved = 0;
    pseudo.protocol = 6; 
    pseudo.tcp_length = htons(tcp_segment_len);

    uint8_t* tcp_verify_buf = new uint8_t[sizeof(tcp_pseudo_header) + tcp_segment_len];
    std::memcpy(tcp_verify_buf, &pseudo, sizeof(tcp_pseudo_header));
    std::memcpy(tcp_verify_buf + sizeof(tcp_pseudo_header), tcp_hdr, tcp_segment_len);

    uint16_t tcp_csum = calculate_checksum(tcp_verify_buf, sizeof(tcp_pseudo_header) + tcp_segment_len);
    delete[] tcp_verify_buf; 

    if (tcp_csum != 0) return; // Strict TCP Checksum

    // 7. Safe Option Parsing (Prevent reading past memory)
    int options_len = tcp_header_len - 20; 
    int parsed_mss = -1;

    if (options_len > 0 && (tcp_hdr->flags & 0x02)) { 
        const uint8_t* opt_ptr = buffer + ip_header_len + 20;
        int bytes_read = 0;

        while (bytes_read < options_len) {
            uint8_t opt_type = opt_ptr[bytes_read];
            if (opt_type == 0) break;
            else if (opt_type == 1) bytes_read += 1;
            else {
                if (bytes_read + 1 >= options_len) break;
                uint8_t opt_len = opt_ptr[bytes_read + 1];
                if (opt_len == 0) break;
                
                // Safe bounds check: Ensure we have enough bytes left before reading MSS
                if (opt_type == 2 && opt_len == 4 && bytes_read + 4 <= options_len) { 
                    uint16_t raw_mss;
                    std::memcpy(&raw_mss, opt_ptr + bytes_read + 2, 2);
                    parsed_mss = ntohs(raw_mss);
                }
                bytes_read += opt_len; 
            }
        }
        // Fallback if SYN was sent but no MSS option was found
        peer_mss = (parsed_mss != -1) ? parsed_mss : 536;
    }

    int payload_len = tcp_segment_len - tcp_header_len;

    // Log the packet safely
    packet_logger.log_packet(false, ip_hdr->saddr, ntohs(tcp_hdr->source), 
                             ip_hdr->daddr, ntohs(tcp_hdr->dest), 
                             ip_hdr, tcp_hdr, payload_len, parsed_mss);

    if (tcp_hdr->flags & 0x04) {
        if (state != TcpState::LISTEN) {
            std::cerr << "Received RST. Aborting connection.\n";
            state = TcpState::CLOSED;
        }
        return; 
    }

    uint32_t peer_seq = ntohl(tcp_hdr->seq);
    uint32_t peer_ack = ntohl(tcp_hdr->ack_seq);
    uint8_t flags = tcp_hdr->flags;

    // ==========================================
    // 3-Way Handshake State Transitions
    // ==========================================
    if (state == TcpState::LISTEN) {
        if ((flags & 0x02) && !(flags & 0x10)) { 

            // DYNAMIC 4-TUPLE BINDING (Replies to address SYN was sent to)
            dest_ip_raw = ip_hdr->saddr;
            dest_port = ntohs(tcp_hdr->source);
            src_ip_raw = ip_hdr->daddr; 
            
            char ip_str[INET_ADDRSTRLEN];
            inet_ntop(AF_INET, &dest_ip_raw, ip_str, INET_ADDRSTRLEN);
            dest_ip_str = ip_str;
            inet_ntop(AF_INET, &src_ip_raw, ip_str, INET_ADDRSTRLEN);
            src_ip_str = ip_str;

            state = TcpState::SYN_RCVD;
            ack_num = peer_seq + 1; 
            
            send_buf.init(seq_num + 1, peer_mss);
            recv_buf.init(ack_num);
            
            handshake_start_time = std::chrono::steady_clock::now();
            std::cerr << "Received SYN. Sending SYN-ACK...\n";
            build_and_send_packet(0x12); 
        }
    } 
    else if (state == TcpState::SYN_SENT) {
        if ((flags & 0x02) && (flags & 0x10)) { 
            if (peer_ack == seq_num + 1) { 
                state = TcpState::ESTABLISHED;
                seq_num++; 
                ack_num = peer_seq + 1;
                
                send_buf.init(seq_num, peer_mss);
                recv_buf.init(ack_num);
                
                std::cerr << "Received SYN-ACK. Sending ACK. Connection ESTABLISHED!\n";
                build_and_send_packet(0x10);
            }
        }
    }
    else if (state == TcpState::SYN_RCVD) {
        if ((flags & 0x10) && !(flags & 0x02)) { 
            if (peer_ack == seq_num + 1) {
                state = TcpState::ESTABLISHED;
                seq_num++; 
                std::cerr << "Received final ACK. Connection ESTABLISHED!\n";
            }
        }
    }


    // ==========================================
    // Data Handling (Phase 4: T10, T11, T12)
    // ==========================================
    if (state == TcpState::ESTABLISHED) {

        // Handle incoming ACKs for our sliding window
        if (flags & 0x10) {
            bool fast_retransmit = send_buf.handle_ack(peer_ack, ntohs(tcp_hdr->window), payload_len);
            if (fast_retransmit) {
                OutgoingSegment seg = send_buf.get_retransmission_segment();
                if (!seg.payload.empty()) {
                    build_and_send_packet_explicit(0x18, seg.seq, recv_buf.get_ack_num(), seg.payload.data(), seg.payload.size());
                }
            }
        }
        // Handle incoming payload logic
        if (payload_len > 0) {
            const uint8_t* payload_ptr = buffer + ip_header_len + tcp_header_len;
            recv_buf.add_segment(peer_seq, payload_ptr, payload_len);
            
            // Send an immediate ACK mapping to the new contiguous data boundary
            build_and_send_packet_explicit(0x10, send_buf.get_send_nxt(), recv_buf.get_ack_num());
        }
        
        // Push any newly freed-up chunks
        flush_send_buffer();

        // DYNAMIC TEARDOWN: Check if we were waiting to disconnect and the last ACK just arrived
        if (disconnect_pending && send_buf.is_done()) {
            seq_num = send_buf.get_send_nxt();
            ack_num = recv_buf.get_ack_num();
            state = TcpState::FIN_WAIT_1;
            std::cerr << "All data safely transmitted and ACKed. Sending FIN...\n";
            build_and_send_packet(0x11);
            handshake_start_time = std::chrono::steady_clock::now();
        }
    }

    // ==========================================
    // Teardown State Transitions (T9 Requirement)[cite: 41]
    // ==========================================
    if (state == TcpState::FIN_WAIT_1 && (flags & 0x10)) {
        if (peer_ack == seq_num + 1) { 
            state = TcpState::FIN_WAIT_2; 
            seq_num++; 
            handshake_start_time = std::chrono::steady_clock::now();
            std::cerr << "FIN acknowledged. Moving to FIN_WAIT_2...\n";
        }
    }

    if (flags & 0x01) { // FIN Flag
        // DYNAMIC FIN ORDERING: Only process the FIN if all prior data has been received!
        if (peer_seq + payload_len == recv_buf.get_ack_num()) {
            
            if (state == TcpState::ESTABLISHED) {
                // Passive close: extract the current buffer sequence values
                seq_num = send_buf.get_send_nxt();
                ack_num = recv_buf.get_ack_num() + 1; // +1 to ACK the FIN
                state = TcpState::LAST_ACK;
                std::cerr << "Received in-order FIN. Sending FIN-ACK...\n";
                build_and_send_packet(0x11); 
                handshake_start_time = std::chrono::steady_clock::now(); 
            } 
            else if (state == TcpState::FIN_WAIT_1 || state == TcpState::FIN_WAIT_2) {
                ack_num = recv_buf.get_ack_num() + 1; // +1 to ACK the FIN
                state = TcpState::CLOSED;
                std::cerr << "Received peer FIN. Sending final ACK. Connection CLOSED!\n";
                build_and_send_packet(0x10); 
            }
        } else {
            // FIN arrived out-of-order. Ignore it. The peer will retransmit it 
            // once we ACK the missing data.
            std::cerr << "Received out-of-order FIN. Ignoring until missing data arrives.\n";
        }
    }

    if (state == TcpState::LAST_ACK && (flags & 0x10) && !(flags & 0x01)) {
        if (peer_ack == seq_num + 1) {
            state = TcpState::CLOSED;
            std::cerr << "Received final ACK. Connection completely CLOSED!\n";
        }
    }


}

// Wrapper for control packets
void TcpConnection::build_and_send_packet(uint8_t flags, const uint8_t* payload, size_t payload_len) {
    build_and_send_packet_explicit(flags, seq_num, ack_num, payload, payload_len);
}

// Explicit builder used by the Phase 4 sliding window
void TcpConnection::build_and_send_packet_explicit(uint8_t flags, uint32_t seq, uint32_t ack, const uint8_t* payload, size_t payload_len) {
    bool has_syn = (flags & 0x02) != 0;
    size_t tcp_options_len = has_syn ? 4 : 0; 
    size_t tcp_header_total_len = sizeof(tcp_header) + tcp_options_len;
    size_t total_packet_len = sizeof(ipv4_header) + tcp_header_total_len + payload_len;

    uint8_t* packet = new uint8_t[total_packet_len];
    std::memset(packet, 0, total_packet_len);

    ipv4_header* ip_hdr = reinterpret_cast<ipv4_header*>(packet);
    ip_hdr->version_ihl = 0x45; 
    ip_hdr->tot_len = htons(total_packet_len);

    if (ip_id == 0) ip_id = 1; // T1 Requirement: Must be non-zero[cite: 26]
    ip_hdr->id = htons(ip_id++); 
    
    ip_hdr->ttl = 64;           
    ip_hdr->protocol = 6;       
    ip_hdr->saddr = src_ip_raw;
    ip_hdr->daddr = dest_ip_raw;
    ip_hdr->check = calculate_checksum(ip_hdr, sizeof(ipv4_header));

    tcp_header* tcp_hdr = reinterpret_cast<tcp_header*>(packet + sizeof(ipv4_header));
    tcp_hdr->source = htons(src_port);
    tcp_hdr->dest = htons(dest_port);
    tcp_hdr->seq = htonl(seq);   // Now explicitly bound to the sliding window
    tcp_hdr->ack_seq = htonl(ack);
    
    uint8_t doff_words = tcp_header_total_len / 4;
    tcp_hdr->doff_res1 = (doff_words << 4);
    tcp_hdr->flags = flags;
    tcp_hdr->window = htons(65535); 

    if (has_syn) {
        uint8_t* opt_ptr = packet + sizeof(ipv4_header) + sizeof(tcp_header);
        opt_ptr[0] = 2; 
        opt_ptr[1] = 4; 
        uint16_t mss_net = htons(our_mss);
        std::memcpy(opt_ptr + 2, &mss_net, 2);
    }

    if (payload_len > 0 && payload != nullptr) {
        uint8_t* payload_ptr = packet + sizeof(ipv4_header) + tcp_header_total_len;
        std::memcpy(payload_ptr, payload, payload_len);
    }

    tcp_pseudo_header pseudo;
    pseudo.saddr = src_ip_raw;
    pseudo.daddr = dest_ip_raw;
    pseudo.reserved = 0;
    pseudo.protocol = 6;
    pseudo.tcp_length = htons(tcp_header_total_len + payload_len);

    size_t tcp_csum_len = sizeof(tcp_pseudo_header) + tcp_header_total_len + payload_len;
    uint8_t* tcp_csum_buf = new uint8_t[tcp_csum_len];
    
    std::memcpy(tcp_csum_buf, &pseudo, sizeof(tcp_pseudo_header));
    std::memcpy(tcp_csum_buf + sizeof(tcp_pseudo_header), tcp_hdr, tcp_header_total_len + payload_len);
    
    tcp_hdr->check = calculate_checksum(tcp_csum_buf, tcp_csum_len);
    delete[] tcp_csum_buf;

    int mss_val = has_syn ? our_mss : -1;
    packet_logger.log_packet(true, src_ip_raw, src_port, dest_ip_raw, dest_port, 
                             ip_hdr, tcp_hdr, payload_len, mss_val);
    
    socket.send_packet(packet, total_packet_len, dest_ip_str);
    
    last_flags_sent = flags;
    last_packet_sent_time = std::chrono::steady_clock::now();

    delete[] packet; 
}


void TcpConnection::check_timeouts() {
    if (state == TcpState::CLOSED || state == TcpState::LISTEN) {
        return; 
    }

    auto now = std::chrono::steady_clock::now();
    auto total_elapsed = std::chrono::duration_cast<std::chrono::seconds>(now - handshake_start_time).count();
    auto time_since_last_packet = std::chrono::duration_cast<std::chrono::milliseconds>(now - last_packet_sent_time).count();

    // T7: Handshake Timers
    if (state == TcpState::SYN_SENT || state == TcpState::SYN_RCVD) {
        if (total_elapsed >= 6) {
            std::cerr << "Handshake timeout: 6 seconds elapsed. Aborting.\n";
            state = TcpState::CLOSED;
        } else if (time_since_last_packet >= 1000) {
            std::cerr << "Retransmitting Handshake (SYN/SYN-ACK)...\n";
            build_and_send_packet(last_flags_sent);
        }
    }
    // T10 & T14: Data Transfer Timers
    else if (state == TcpState::ESTABLISHED) {
        bool abort = false;
        if (send_buf.check_timeouts(abort)) {
            OutgoingSegment seg = send_buf.get_retransmission_segment();
            if (!seg.payload.empty()) {
                build_and_send_packet_explicit(0x18, seg.seq, recv_buf.get_ack_num(), seg.payload.data(), seg.payload.size());
            }
        }
        if (abort) {
            std::cerr << "Connection aborted due to 10s RTO limit.\n";
            state = TcpState::CLOSED;
        }
    }
    // T9: Teardown Timers
    else if (state == TcpState::FIN_WAIT_1 || state == TcpState::FIN_WAIT_2 || state == TcpState::LAST_ACK) {
        if (total_elapsed >= 2) {
            std::cerr << "Teardown timeout: 2 seconds elapsed. Forcing CLOSED.\n";
            state = TcpState::CLOSED;
        } 
        else if (time_since_last_packet >= 1000 && (state == TcpState::FIN_WAIT_1 || state == TcpState::LAST_ACK)) {
            std::cerr << "Retransmitting FIN...\n";
            build_and_send_packet(last_flags_sent);
        }
    }
}