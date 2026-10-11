#include "send_buffer.h"
#include <iostream>

SendBuffer::SendBuffer() : send_una(0), send_nxt(0), peer_window(65535), 
                           eff_mss(1460), cwnd(1460), ssthresh(65535), 
                           dup_ack_count(0), timer_running(false) {}

void SendBuffer::init(uint32_t isn_plus_one, uint16_t peer_mss) {
    send_una = isn_plus_one;
    send_nxt = isn_plus_one;
    
    eff_mss = std::min((uint16_t)1460, peer_mss);
    
    cwnd = eff_mss; 
    ssthresh = 65535;
    last_ack_time = std::chrono::steady_clock::now();
}

void SendBuffer::enqueue_data(const uint8_t* data, size_t len) {
    data_buffer.insert(data_buffer.end(), data, data + len);
}

std::vector<OutgoingSegment> SendBuffer::get_packets_to_send() {
    std::vector<OutgoingSegment> packets;

    while (true) {
        uint32_t bytes_in_flight = send_nxt - send_una;
        uint32_t allowed_window = std::min((uint32_t)cwnd, peer_window);

        if (bytes_in_flight >= allowed_window) break; 

        uint32_t available_space = allowed_window - bytes_in_flight;
        uint32_t buffered_unacked = data_buffer.size() - bytes_in_flight;
        
        if (buffered_unacked == 0) break; 

        uint32_t chunk_size = std::min({available_space, buffered_unacked, (uint32_t)eff_mss});

        OutgoingSegment seg;
        seg.seq = send_nxt;
        
        auto start_it = data_buffer.begin() + bytes_in_flight;
        seg.payload = std::vector<uint8_t>(start_it, start_it + chunk_size);
        
        packets.push_back(seg);
        send_nxt += chunk_size;

        if (!timer_running) {
            rto_timer = std::chrono::steady_clock::now();
            timer_running = true;
        }
    }
    return packets;
}

bool SendBuffer::handle_ack(uint32_t ack_num, uint32_t advertised_window, size_t payload_len) {
    int32_t diff = ack_num - send_una;
    int32_t diff_nxt = ack_num - send_nxt; 

    if (diff_nxt > 0) {
        return false;
    }

    // FIX: Update window ONLY for valid/current ACKs, not stale ones
    peer_window = advertised_window;

    if (diff > 0) {
        data_buffer.erase(data_buffer.begin(), data_buffer.begin() + diff);
        send_una = ack_num;
        last_ack_time = std::chrono::steady_clock::now();
        dup_ack_count = 0;

        if (cwnd < ssthresh) {
            cwnd += eff_mss; 
        } else {
            cwnd += ((double)eff_mss * eff_mss) / cwnd; 
        }

        if (send_una == send_nxt) {
            timer_running = false; 
        } else {
            rto_timer = std::chrono::steady_clock::now(); 
        }
        return false;
    } 
    else if (diff == 0 && send_una != send_nxt && payload_len == 0) {
        dup_ack_count++;
        
        if (dup_ack_count == 3) {
            std::cerr << "3 Duplicate ACKs received. Fast Retransmitting...\n";
            double flight_size = send_nxt - send_una;
            ssthresh = std::max(std::min(cwnd, flight_size) / 2.0, (double)(2 * eff_mss));
            cwnd = ssthresh; 
            return true; 
        }
    }
    return false;
}

bool SendBuffer::check_timeouts(bool& abort_connection) {
    abort_connection = false;
    auto now = std::chrono::steady_clock::now();

    if (send_una != send_nxt || !data_buffer.empty()) {
        if (std::chrono::duration_cast<std::chrono::seconds>(now - last_ack_time).count() >= 10) {
            abort_connection = true;
            return false;
        }
    } else {
        last_ack_time = now;
    }

    if (timer_running && std::chrono::duration_cast<std::chrono::milliseconds>(now - rto_timer).count() >= 900) {
        std::cerr << "1-second RTO fired. Retransmitting and backing off...\n";
        
        double flight_size = send_nxt - send_una;
        ssthresh = std::max(std::min(cwnd, flight_size) / 2.0, (double)(2 * eff_mss));
        cwnd = eff_mss; 
        dup_ack_count = 0;
        
        rto_timer = now; 
        return true;     
    }

    return false;
}

OutgoingSegment SendBuffer::get_retransmission_segment() {
    OutgoingSegment seg;
    seg.seq = send_una;
    
    uint32_t chunk_size = std::min((uint32_t)eff_mss, (uint32_t)data_buffer.size());
    seg.payload = std::vector<uint8_t>(data_buffer.begin(), data_buffer.begin() + chunk_size);
    
    return seg;
}