#include "../include/receive_buffer.h"

ReceiveBuffer::ReceiveBuffer()
    : rcv_nxt(0), pending_fin_seq(0), pending_fin(false), received_fin(false) {}

void ReceiveBuffer::init(uint32_t isn_plus_one) {
    rcv_nxt = isn_plus_one;
    pending_fin_seq = 0;
    pending_fin = false;
    received_fin = false;
    out_of_order_buf.clear();
    in_order_data.clear();
}

void ReceiveBuffer::add_segment(uint32_t seq, const uint8_t* payload, size_t len) {
    if (len == 0) return;

    uint32_t seq_end = seq + len;

    int32_t diff_end = static_cast<int32_t>(seq_end - rcv_nxt);
    if (diff_end <= 0) return;

    int32_t diff_start = static_cast<int32_t>(seq - rcv_nxt);
    if (diff_start > 65535) return;

    const uint8_t* actual_payload = payload;
    size_t actual_len = len;
    uint32_t actual_seq = seq;

    if (diff_start < 0) {
        uint32_t overlap = rcv_nxt - seq;
        actual_payload += overlap;
        actual_len -= overlap;
        actual_seq = rcv_nxt;
    }

    // Retain the duplicate segment that contains the longest contiguous tail.
    auto existing = out_of_order_buf.find(actual_seq);
    if (existing == out_of_order_buf.end()) {
        out_of_order_buf.emplace(
            actual_seq, std::vector<uint8_t>(actual_payload, actual_payload + actual_len));
    } else if (existing->second.size() < actual_len) {
        existing->second.assign(actual_payload, actual_payload + actual_len);
    }

    // Drain contiguous segments, trimming any bytes already acknowledged.
    auto it = out_of_order_buf.begin();
    while (it != out_of_order_buf.end()) {
        int32_t start_dist = it->first - rcv_nxt;
        int32_t end_dist = (it->first + it->second.size()) - rcv_nxt;

        if (end_dist <= 0) {
            it = out_of_order_buf.erase(it);
        } else if (start_dist <= 0) {
            uint32_t overlap = (start_dist < 0) ? -start_dist : 0;
            in_order_data.insert(in_order_data.end(), it->second.begin() + overlap, it->second.end());
            rcv_nxt += (it->second.size() - overlap);
            it = out_of_order_buf.erase(it);
        } else {
            break;
        }
    }

    consume_pending_fin();
}

void ReceiveBuffer::note_fin(uint32_t seq) {
    if (received_fin) return;
    if (!pending_fin) {
        pending_fin_seq = seq;
        pending_fin = true;
    }
    consume_pending_fin();
}

void ReceiveBuffer::consume_pending_fin() {
    if (pending_fin && pending_fin_seq == rcv_nxt) {
        ++rcv_nxt;
        pending_fin = false;
        received_fin = true;
    }
}

uint32_t ReceiveBuffer::get_ack_num() const {
    return rcv_nxt;
}

std::vector<uint8_t> ReceiveBuffer::pull_ready_data() {
    std::vector<uint8_t> data = in_order_data;
    in_order_data.clear();
    return data;
}