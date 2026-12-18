#include <algorithm>

#include "../include/send_buffer.h"
#include "../include/protocols.h"

namespace {
constexpr int RTO_MS = 900;
constexpr int NO_PROGRESS_GIVE_UP_S = 10;
constexpr double INITIAL_SSTHRESH = 65535;
}

SendBuffer::SendBuffer() : send_una(0), send_nxt(0), send_max(0), recover(0), peer_window(65535),
                           eff_mss(LOCAL_MSS), cwnd(LOCAL_MSS), ssthresh(INITIAL_SSTHRESH),
                           dup_ack_count(0), in_fast_recovery(false),
                           timer_running(false) {}

void SendBuffer::init(uint32_t isn_plus_one, uint16_t peer_mss) {
    send_una = isn_plus_one;
    send_nxt = isn_plus_one;
    send_max = isn_plus_one;
    recover = isn_plus_one;
    in_fast_recovery = false;
    dup_ack_count = 0;
    eff_mss = std::min(LOCAL_MSS, peer_mss);
    cwnd = eff_mss;
    ssthresh = INITIAL_SSTHRESH;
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
        // avoid tiny segments, unless the peer's window is tiny
        if (chunk_size < eff_mss && chunk_size < buffered_unacked && bytes_in_flight > 0) break;

        OutgoingSegment seg;
        seg.seq = send_nxt;

        auto start_it = data_buffer.begin() + bytes_in_flight;
        seg.payload = std::vector<uint8_t>(start_it, start_it + chunk_size);

        packets.push_back(seg);
        send_nxt += chunk_size;
        if (static_cast<int32_t>(send_nxt - send_max) > 0) {
            send_max = send_nxt;
        }

        if (!timer_running) {
            rto_timer = std::chrono::steady_clock::now();
            timer_running = true;
        }
    }
    return packets;
}

bool SendBuffer::handle_ack(uint32_t ack_num, uint32_t advertised_window,
                            size_t payload_len, uint8_t tcp_flags) {
    int32_t diff = ack_num - send_una;
    int32_t diff_max = ack_num - send_max;

    if (diff_max > 0) return false;

    // window updates are not dup ACKs
    const bool window_unchanged = advertised_window == peer_window;

    if (diff >= 0) {
        peer_window = advertised_window;
    }

    if (diff > 0) {
        const bool partial_recovery_ack =
            in_fast_recovery && static_cast<int32_t>(ack_num - recover) < 0;
        data_buffer.erase(data_buffer.begin(), data_buffer.begin() + diff);
        send_una = ack_num;
        if (static_cast<int32_t>(send_nxt - ack_num) < 0) {
            send_nxt = ack_num;
        }
        last_ack_time = std::chrono::steady_clock::now();
        dup_ack_count = 0;

        if (in_fast_recovery) {
            if (partial_recovery_ack) {
                cwnd = std::max(static_cast<double>(eff_mss),
                                cwnd - diff + eff_mss);
            } else {
                cwnd = ssthresh;
                in_fast_recovery = false;
            }
        } else {
            if (cwnd < ssthresh) {
                cwnd += std::min(diff, static_cast<int32_t>(eff_mss));
            } else {
                cwnd += eff_mss * static_cast<double>(diff) / cwnd;
            }
        }

        if (send_una == send_max) timer_running = false;
        else rto_timer = std::chrono::steady_clock::now();

        return partial_recovery_ack;
    }
    else if (diff == 0 && send_una != send_max && payload_len == 0 &&
             window_unchanged &&
             (tcp_flags & (FLAG_SYN | FLAG_FIN)) == 0) {
        if (in_fast_recovery) {
            cwnd += eff_mss;
        } else {
            dup_ack_count++;
            if (dup_ack_count == 3 &&
                static_cast<int32_t>(ack_num - recover) >= 0) {
                double flight_size = send_max - send_una;
                ssthresh = std::max(std::min(cwnd, flight_size) / 2.0,
                                    static_cast<double>(2 * eff_mss));
                cwnd = ssthresh + 3.0 * eff_mss;
                recover = send_max;
                in_fast_recovery = true;
                return true;
            }
        }
    }
    return false;
}

bool SendBuffer::check_timeouts(bool& abort_connection) {
    abort_connection = false;
    auto now = std::chrono::steady_clock::now();

    if (send_una != send_nxt || !data_buffer.empty()) {
        if (std::chrono::duration_cast<std::chrono::seconds>(now - last_ack_time).count() >= NO_PROGRESS_GIVE_UP_S) {
            abort_connection = true;
            return false;
        }
    } else {
        last_ack_time = now;
    }

    if (timer_running && std::chrono::duration_cast<std::chrono::milliseconds>(now - rto_timer).count() >= RTO_MS) {
        double flight_size = send_max - send_una;
        ssthresh = std::max(std::min(cwnd, flight_size) / 2.0, (double)(2 * eff_mss));
        cwnd = eff_mss;
        dup_ack_count = 0;
        in_fast_recovery = false;
        recover = send_max;
        send_nxt = send_una;
        rto_timer = now;
        return true;
    }
    return false;
}

OutgoingSegment SendBuffer::get_retransmission_segment() {
    OutgoingSegment seg;
    seg.seq = send_una;

    uint32_t flight = send_max - send_una;
    uint32_t chunk_size = std::min({(uint32_t)eff_mss, (uint32_t)data_buffer.size(), flight});
    seg.payload = std::vector<uint8_t>(data_buffer.begin(), data_buffer.begin() + chunk_size);

    return seg;
}
