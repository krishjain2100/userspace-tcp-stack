#pragma once
#include <cstdint>
#include <deque>
#include <chrono>
#include <vector>
#include <algorithm>

struct OutgoingSegment {
    uint32_t seq;
    std::vector<uint8_t> payload;
};

class SendBuffer {
private:
    uint32_t send_una; // oldest unacked
    uint32_t send_nxt; // next to send
    uint32_t send_max; // highest ever sent
    uint32_t recover;  // send_max when recovery began

    std::deque<uint8_t> data_buffer;

    uint32_t peer_window;
    uint16_t eff_mss; // min(LOCAL_MSS, peer_mss)

    double cwnd;
    double ssthresh;
    uint32_t dup_ack_count;
    bool in_fast_recovery;

    std::chrono::steady_clock::time_point rto_timer;
    std::chrono::steady_clock::time_point last_ack_time;
    bool timer_running;

public:
    SendBuffer();

    void init(uint32_t isn_plus_one, uint16_t peer_mss);

    void enqueue_data(const uint8_t* data, size_t len);

    std::vector<OutgoingSegment> get_packets_to_send();

    // true = fast retransmit
    bool handle_ack(uint32_t ack_num, uint32_t advertised_window, size_t payload_len, uint8_t tcp_flags);

    // true = RTO fired
    bool check_timeouts(bool& abort_connection);

    bool is_done() const { return data_buffer.empty(); }
    size_t queued_bytes() const { return data_buffer.size(); }

    OutgoingSegment get_retransmission_segment();

    uint32_t get_send_nxt() const { return send_nxt; }
    uint32_t get_send_una() const { return send_una; }
    uint32_t get_send_max() const { return send_max; }

    bool blocked_by_zero_window() const {
        return peer_window == 0 && send_una == send_nxt && !data_buffer.empty();
    }
};
