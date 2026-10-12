#pragma once
#include <cstdint>
#include <deque>
#include <chrono>
#include <vector>
#include <algorithm>

// A simple structure to represent a payload chunk and its sequence number
struct OutgoingSegment {
    uint32_t seq;
    std::vector<uint8_t> payload;
};

class SendBuffer {
private:
    uint32_t send_una; // Oldest unacknowledged sequence number
    uint32_t send_nxt; // The sequence number for the NEXT byte we will send
    uint32_t send_max; // Highest sequence number ever sent
    uint32_t recover;  // High sequence number sent when fast recovery begins

    // Deque allows us to efficiently drop acknowledged bytes from the front
    std::deque<uint8_t> data_buffer;

    // Window controls (T10 & T3 Requirements)
    uint32_t peer_window;
    uint16_t eff_mss; // Effective MSS = min(1460, peer_mss)

    // Congestion Control Variables (T14 Requirement)
    double cwnd;
    double ssthresh;
    uint32_t dup_ack_count;
    bool in_fast_recovery;

    // Timer Variables (T10 Requirement)
    std::chrono::steady_clock::time_point rto_timer;
    std::chrono::steady_clock::time_point last_ack_time;
    bool timer_running;

public:
    SendBuffer();

    // Sets up the buffer immediately after the handshake
    void init(uint32_t isn_plus_one, uint16_t peer_mss);

    // The HTTP application calls this to push large files to the TCP stack
    void enqueue_data(const uint8_t* data, size_t len);

    // Pulls the next legal chunks of data based on the cwnd and peer window
    std::vector<OutgoingSegment> get_packets_to_send();

    // Updates the window. Returns true if a Fast Retransmit (3 dup ACKs) is triggered.
    bool handle_ack(uint32_t ack_num, uint32_t advertised_window, size_t payload_len, uint8_t tcp_flags);

    // Checks the 1s and 10s timers. Returns true if a normal timeout retransmission is needed.
    bool check_timeouts(bool& abort_connection);

    bool is_done() const { return data_buffer.empty(); }
    size_t queued_bytes() const { return data_buffer.size(); }

    // Fetches the exact oldest unacknowledged segment when a drop is detected
    OutgoingSegment get_retransmission_segment();

    // Getters
    uint32_t get_send_nxt() const { return send_nxt; }
    uint32_t get_send_una() const { return send_una; }
    uint32_t get_send_max() const { return send_max; }
    bool has_unacked_data() const { return send_una != send_nxt; }
    bool is_empty() const { return data_buffer.empty() && !has_unacked_data(); }
};