#include "tcp_connection.h"
#include "utils.h"
#include <iostream>
#include <cstring>
#include <arpa/inet.h>
#include "logger.h"
#include <random>

uint32_t TcpConnection::generate_isn() {
    std::random_device rd;
    std::mt19937 gen(rd());
    std::uniform_int_distribution<uint32_t> dis(0, 0xFFFFFFFF);
    return dis(gen);
}

TcpConnection::TcpConnection(RawSocket& sock, const std::string& s_ip, uint16_t s_port, 
                             const std::string& d_ip, uint16_t d_port)
    : socket(sock), state(TcpState::CLOSED), 
      src_ip_str(s_ip), src_port(s_port), 
      dest_ip_str(d_ip), dest_port(d_port),
      peer_mss(536) { // FIX: Default to standard 536 if missing from SYN
    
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
    if (state == TcpState::ESTABLISHED || state == TcpState::CLOSE_WAIT) {
        disconnect_pending = true;
        
        if (send_buf.is_done()) {
            disconnect_pending = false; 
            seq_num = send_buf.get_send_nxt();
            ack_num = recv_buf.get_ack_num() + (state == TcpState::CLOSE_WAIT ? 1 : 0);
            
            if (state == TcpState::ESTABLISHED) {
                state = TcpState::FIN_WAIT_1;
            } else if (state == TcpState::CLOSE_WAIT) {
                state = TcpState::LAST_ACK;
            }
            
            std::cerr << "Buffer empty. Initiating teardown. Sending FIN...\n";
            build_and_send_packet(0x11);
            handshake_start_time = std::chrono::steady_clock::now();
        } 
    }
}

void TcpConnection::send_data(const uint8_t* data, size_t len) {
    send_buf.enqueue_data(data, len);
    flush_send_buffer();
}

std::vector<uint8_t> TcpConnection::receive_data() {
    return recv_buf.pull_ready_data();
}

void TcpConnection::flush_send_buffer() {
    if (state != TcpState::ESTABLISHED && state != TcpState::CLOSE_WAIT) return;
    
    uint32_t current_ack = recv_buf.get_ack_num();
    if (state == TcpState::CLOSE_WAIT || state == TcpState::LAST_ACK || state == TcpState::CLOSING) {
        current_ack++;
    }
    
    auto packets = send_buf.get_packets_to_send();
    for (const auto& pkt : packets) {
        build_and_send_packet_explicit(0x18, pkt.seq, current_ack, pkt.payload.data(), pkt.payload.size());
    }
}

void TcpConnection::parse_packet(const uint8_t* buffer, size_t length) {
    if (length < 40) return; 

    const ipv4_header* ip_hdr = reinterpret_cast<const ipv4_header*>(buffer);
    
    if ((ip_hdr->version_ihl >> 4) != 4) return; 
    int ip_header_len = (ip_hdr->version_ihl & 0x0F) * 4;
    if (ip_header_len < 20 || ip_header_len > length) return; 
    if (ip_hdr->protocol != 6) return; 

    uint16_t actual_ip_len = ntohs(ip_hdr->tot_len);
    if (actual_ip_len > length || actual_ip_len < ip_header_len + 20) return; 

    const tcp_header* tcp_hdr = reinterpret_cast<const tcp_header*>(buffer + ip_header_len);
    
    if (state == TcpState::LISTEN) {
        if (tcp_hdr->dest != htons(src_port)) return; 
        // FIX: Mask out upper bits (ECN/CWR) so valid SYNs aren't dropped
        if ((tcp_hdr->flags & 0x3F) != 0x02) return;
    } else {
        if (ip_hdr->saddr != dest_ip_raw || ip_hdr->daddr != src_ip_raw ||
            tcp_hdr->source != htons(dest_port) || tcp_hdr->dest != htons(src_port)) {
            return; 
        }
    }

    if (calculate_checksum(buffer, ip_header_len) != 0) return; 

    int tcp_segment_len = actual_ip_len - ip_header_len;
    int tcp_header_len = (tcp_hdr->doff_res1 >> 4) * 4;
    
    if (tcp_header_len < 20 || tcp_header_len > tcp_segment_len) return;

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

    if (tcp_csum != 0) return; 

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
                
                if (opt_type == 2 && opt_len == 4 && bytes_read + 4 <= options_len) { 
                    uint16_t raw_mss;
                    std::memcpy(&raw_mss, opt_ptr + bytes_read + 2, 2);
                    parsed_mss = ntohs(raw_mss);
                }
                bytes_read += opt_len; 
            }
        }
        if (parsed_mss > 0) peer_mss = parsed_mss;
    }

    int payload_len = tcp_segment_len - tcp_header_len;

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

    if (state == TcpState::LISTEN) {
        if ((flags & 0x02) && !(flags & 0x10)) { 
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
        // FIX: Re-answer duplicate SYN with SYN-ACK so peer stops timing out
        else if ((flags & 0x3F) == 0x02) {
            std::cerr << "Received duplicate SYN. Re-sending SYN-ACK...\n";
            build_and_send_packet(0x12);
        }
    }

    if (state == TcpState::ESTABLISHED || state == TcpState::CLOSE_WAIT || 
        state == TcpState::FIN_WAIT_1 || state == TcpState::FIN_WAIT_2) {
        
        // FIX: Re-answer duplicate SYN-ACK with ACK so peer stops timing out
        if ((flags & 0x3F) == 0x12 && state == TcpState::ESTABLISHED) {
            std::cerr << "Received duplicate SYN-ACK. Re-sending ACK...\n";
            build_and_send_packet_explicit(0x10, send_buf.get_send_nxt(), recv_buf.get_ack_num());
        }
        
        if (flags & 0x10) {
            bool fast_retransmit = send_buf.handle_ack(peer_ack, ntohs(tcp_hdr->window), payload_len);
            if (fast_retransmit) {
                OutgoingSegment seg = send_buf.get_retransmission_segment();
                if (!seg.payload.empty()) {
                    build_and_send_packet_explicit(0x18, seg.seq, recv_buf.get_ack_num(), seg.payload.data(), seg.payload.size());
                }
            }
        }
        if (payload_len > 0) {
            const uint8_t* payload_ptr = buffer + ip_header_len + tcp_header_len;
            recv_buf.add_segment(peer_seq, payload_ptr, payload_len);
            
            uint32_t current_ack = recv_buf.get_ack_num();
            if (state == TcpState::CLOSE_WAIT || state == TcpState::LAST_ACK || state == TcpState::CLOSING) {
                current_ack++;
            }
            build_and_send_packet_explicit(0x10, send_buf.get_send_nxt(), current_ack);
        }
        
        flush_send_buffer();

        if (disconnect_pending && send_buf.is_done() && 
           (state == TcpState::ESTABLISHED || state == TcpState::CLOSE_WAIT)) {
            
            disconnect_pending = false; 
            seq_num = send_buf.get_send_nxt();
            ack_num = recv_buf.get_ack_num() + (state == TcpState::CLOSE_WAIT ? 1 : 0);
            
            if (state == TcpState::ESTABLISHED) {
                state = TcpState::FIN_WAIT_1;
            } else if (state == TcpState::CLOSE_WAIT) {
                state = TcpState::LAST_ACK;
            }
            
            std::cerr << "All data safely transmitted and ACKed. Sending FIN...\n";
            build_and_send_packet(0x11);
            handshake_start_time = std::chrono::steady_clock::now();
        }
    }

    if (state == TcpState::FIN_WAIT_1 && (flags & 0x10)) {
        if (peer_ack == seq_num + 1) { 
            state = TcpState::FIN_WAIT_2; 
            seq_num++; 
            std::cerr << "FIN acknowledged. Moving to FIN_WAIT_2...\n";
        }
    }

    if (flags & 0x01) { 
        if (peer_seq + payload_len == recv_buf.get_ack_num()) {
            if (state == TcpState::ESTABLISHED) {
                seq_num = send_buf.get_send_nxt(); 
                ack_num = recv_buf.get_ack_num() + 1; 
                state = TcpState::CLOSE_WAIT;
                std::cerr << "Received peer FIN (Half-Close). Sending ACK and entering CLOSE_WAIT...\n";
                build_and_send_packet(0x10); 
            } 
            else if (state == TcpState::FIN_WAIT_1) {
                ack_num = recv_buf.get_ack_num() + 1; 
                state = TcpState::CLOSING;
                std::cerr << "Received peer FIN during FIN_WAIT_1. Sending ACK and entering CLOSING...\n";
                build_and_send_packet(0x10); 
            }
            else if (state == TcpState::FIN_WAIT_2) {
                ack_num = recv_buf.get_ack_num() + 1; 
                state = TcpState::CLOSED;
                std::cerr << "Received peer FIN. Sending final ACK. Connection CLOSED!\n";
                build_and_send_packet(0x10); 
            }
        } else {
            // FIX: Re-answer duplicate FIN so the peer stops timing out
            if (peer_seq < recv_buf.get_ack_num()) {
                std::cerr << "Received duplicate/stale FIN. Re-sending ACK...\n";
                build_and_send_packet_explicit(0x10, send_buf.get_send_nxt(), recv_buf.get_ack_num() + (state == TcpState::CLOSE_WAIT || state == TcpState::LAST_ACK || state == TcpState::CLOSING ? 1 : 0));
            } else {
                std::cerr << "Received out-of-order FIN. Ignoring until missing data arrives.\n";
            }
        }
    }

    if ((state == TcpState::CLOSING || state == TcpState::LAST_ACK) && (flags & 0x10) && !(flags & 0x01)) {
        if (peer_ack == seq_num + 1) {
            state = TcpState::CLOSED;
            std::cerr << "Received final ACK. Connection completely CLOSED!\n";
        }
    }
}

void TcpConnection::build_and_send_packet(uint8_t flags, const uint8_t* payload, size_t payload_len) {
    build_and_send_packet_explicit(flags, seq_num, ack_num, payload, payload_len);
}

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

    if (ip_id == 0) ip_id = 1; 
    ip_hdr->id = htons(ip_id++); 
    
    ip_hdr->ttl = 64;           
    ip_hdr->frag_off = htons(0x4000);
    ip_hdr->protocol = 6;       
    ip_hdr->saddr = src_ip_raw;
    ip_hdr->daddr = dest_ip_raw;
    ip_hdr->check = calculate_checksum(ip_hdr, sizeof(ipv4_header));

    tcp_header* tcp_hdr = reinterpret_cast<tcp_header*>(packet + sizeof(ipv4_header));
    tcp_hdr->source = htons(src_port);
    tcp_hdr->dest = htons(dest_port);
    tcp_hdr->seq = htonl(seq);   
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
    auto total_ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - handshake_start_time).count();
    auto ms_since_last = std::chrono::duration_cast<std::chrono::milliseconds>(now - last_packet_sent_time).count();

    if (state == TcpState::SYN_SENT || state == TcpState::SYN_RCVD) {
        if (total_ms >= 7000) {
            std::cerr << "Handshake timeout (7s). Aborting.\n";
            state = TcpState::CLOSED;
        } else if (ms_since_last >= 900) {
            std::cerr << "Retransmitting Handshake (SYN/SYN-ACK)...\n";
            build_and_send_packet(last_flags_sent);
        }
    }
    else if (state == TcpState::ESTABLISHED || state == TcpState::CLOSE_WAIT) {
        bool abort = false;
        if (send_buf.check_timeouts(abort)) {
            OutgoingSegment seg = send_buf.get_retransmission_segment();
            if (!seg.payload.empty()) {
                build_and_send_packet_explicit(0x18, seg.seq, recv_buf.get_ack_num(), seg.payload.data(), seg.payload.size());
            }
        }
        if (abort) {
            std::cerr << "Connection aborted due to RTO limit.\n";
            state = TcpState::CLOSED;
        }
    }
    else if (state == TcpState::FIN_WAIT_1 || state == TcpState::FIN_WAIT_2 || state == TcpState::LAST_ACK || state == TcpState::CLOSING) {
        if (total_ms >= 1800) {
            std::cerr << "Teardown timeout (1.8s) elapsed. Forcing CLOSED.\n";
            state = TcpState::CLOSED;
        } 
        else if (ms_since_last >= 900 && (state == TcpState::FIN_WAIT_1 || state == TcpState::LAST_ACK || state == TcpState::CLOSING)) {
            std::cerr << "Retransmitting FIN explicitly...\n";
            build_and_send_packet(0x11);
        }
    }
}