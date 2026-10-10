#include "receive_buffer.h"

ReceiveBuffer::ReceiveBuffer() : rcv_nxt(0) {}

void ReceiveBuffer::init(uint32_t isn_plus_one) {
    rcv_nxt = isn_plus_one;
}

void ReceiveBuffer::add_segment(uint32_t seq, const uint8_t* payload, size_t len) {
    if (len == 0) return;

    // --- BUG 1 & 3 FIX: Overlapping & Out-of-Bounds Check ---
    uint32_t seq_end = seq + len;
    
    // Check if the entire segment is strictly in the past (wraparound safe)
    int32_t diff_end = seq_end - rcv_nxt;
    if (diff_end <= 0) return; // Completely old data. Drop it.
    
    // Check if the segment is way outside our advertised window of 65535
    int32_t diff_start = seq - rcv_nxt;
    if (diff_start > 65535) return; // Drop malicious/far-future packets.

    // Slicing logic: If the segment starts in the past but ends in the future, trim it.
    const uint8_t* actual_payload = payload;
    size_t actual_len = len;
    uint32_t actual_seq = seq;
    
    if (diff_start < 0) {
        // seq is behind rcv_nxt, but we already proved seq_end is ahead.
        // Calculate the exact overlap and slice the array.
        uint32_t overlap = rcv_nxt - seq;
        actual_payload += overlap;
        actual_len -= overlap;
        actual_seq = rcv_nxt;
    }

    // T12: Save the segment (whether perfectly aligned or out-of-order)[cite: 25]
    if (out_of_order_buf.find(actual_seq) == out_of_order_buf.end()) {
        out_of_order_buf[actual_seq] = std::vector<uint8_t>(actual_payload, actual_payload + actual_len);
    }

    // --- BUG 2 FIX: Robust Drain Loop ---
    auto it = out_of_order_buf.begin();
    while (it != out_of_order_buf.end()) {
        // Calculate distance considering 32-bit wraparound
        int32_t dist = it->first - rcv_nxt;
        
        if (dist < 0) {
            // Stale entry holding up the line. Erase it and check the next one!
            it = out_of_order_buf.erase(it);
        } 
        else if (dist == 0) {
            // T11: Deliver bytes in order[cite: 25]
            in_order_data.insert(in_order_data.end(), it->second.begin(), it->second.end());
            rcv_nxt += it->second.size();
            it = out_of_order_buf.erase(it);
        } 
        else {
            // The next packet in the queue is legitimately in the future. Stop processing.
            break; 
        }
    }
}

uint32_t ReceiveBuffer::get_ack_num() const {
    return rcv_nxt;
}

std::vector<uint8_t> ReceiveBuffer::pull_ready_data() {
    std::vector<uint8_t> data = in_order_data;
    in_order_data.clear(); // Empty the buffer once the HTTP application reads it
    return data;
}