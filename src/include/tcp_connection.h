#pragma once
#include <cstdint>
#include <string>
#include <chrono>
#include <vector>
#include "protocols.h"
#include "raw_socket.h"
#include "receive_buffer.h"
#include "send_buffer.h"
#include "segment.h"

enum class TcpState {
    CLOSED,
    LISTEN,       // waiting for SYN
    SYN_SENT,     // sent SYN
    SYN_RCVD,     // got SYN, sent SYN-ACK
    ESTABLISHED,
    CLOSE_WAIT,   // got FIN, can still send
    FIN_WAIT_1,   // sent FIN
    FIN_WAIT_2,   // our FIN acked, waiting for theirs
    CLOSING,      // both sent FIN, ours not acked yet
    LAST_ACK      // sent FIN after getting theirs
};

class TcpConnection {
private:
    RawSocket& socket;
    TcpState state;

    std::string src_ip_str;
    uint32_t src_ip_raw;
    uint16_t src_port;

    std::string dest_ip_str;
    uint32_t dest_ip_raw;
    uint16_t dest_port;

    uint32_t local_isn;

    uint16_t peer_mss;
    uint16_t ip_id;

    std::chrono::steady_clock::time_point phase_start;
    std::chrono::steady_clock::time_point last_packet_sent_time;

    ReceiveBuffer recv_buf;
    SendBuffer send_buf;
    bool fin_sent;

    uint32_t generate_isn();
    void flush_send_buffer();
    void maybe_send_fin();
    uint32_t current_send_seq() const;

    bool is_for_this_connection(const Segment& segment) const;
    void on_segment_in_listen(const Segment& segment);
    void on_segment_in_syn_sent(const Segment& segment);
    void on_segment_in_syn_rcvd(const Segment& segment);
    void on_segment_in_open_connection(const Segment& segment);
    void process_ack(const Segment& segment);
    void process_payload_and_fin(const Segment& segment);

    bool disconnect_pending = false;

public:
    TcpConnection(RawSocket& sock, const std::string& s_ip, uint16_t s_port, const std::string& d_ip, uint16_t d_port);

    void parse_packet(const uint8_t* buffer, size_t length);

    void build_and_send_packet(uint8_t flags, const uint8_t* payload = nullptr, size_t payload_len = 0);
    void build_and_send_packet_explicit(uint8_t flags, uint32_t seq, uint32_t ack, const uint8_t* payload = nullptr, size_t payload_len = 0);

    void check_timeouts();

    void connect();
    void listen();
    void disconnect();
    void send_data(const uint8_t* data, size_t len);
    size_t queued_bytes() const { return send_buf.queued_bytes(); }
    std::vector<uint8_t> receive_data();

    TcpState get_state() const { return state; }
};
