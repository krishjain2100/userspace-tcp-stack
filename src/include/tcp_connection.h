#pragma once
#include <cstdint>
#include <string>
#include <chrono>
#include <vector>
#include "protocols.h"
#include "raw_socket.h"
#include "receive_buffer.h"
#include "send_buffer.h"

// The core states of our custom TCP lifecycle
enum class TcpState {
    CLOSED,
    LISTEN,       // Server waiting for an incoming SYN
    SYN_SENT,     // Client sent SYN, waiting for SYN-ACK
    SYN_RCVD,     // Server received SYN, sent SYN-ACK, waiting for ACK
    ESTABLISHED,  // Handshake complete, ready for data
    CLOSE_WAIT,   // Peer sent FIN (half-close), but we are still sending data
    FIN_WAIT_1,   // We sent a FIN, waiting for them to ACK it
    FIN_WAIT_2,   // They ACKed our FIN, now waiting for their FIN
    CLOSING,      // Simultaneous close: we both sent FINs at the same time
    LAST_ACK      // We sent our FIN during CLOSE_WAIT, waiting for final ACK
};

class TcpConnection {
private:
    RawSocket& socket;
    TcpState state;

    // --- The 4-Tuple ---
    std::string src_ip_str;
    uint32_t src_ip_raw;
    uint16_t src_port;

    std::string dest_ip_str;
    uint32_t dest_ip_raw;
    uint16_t dest_port;

    uint32_t local_isn;

    // --- Connection Parameters ---
    const uint16_t our_mss = 1460;
    uint16_t peer_mss;
    uint16_t ip_id;

    // --- Handshake Timers ---
    std::chrono::steady_clock::time_point handshake_start_time;
    std::chrono::steady_clock::time_point last_packet_sent_time;
    std::chrono::steady_clock::time_point fin_sent_time;
    uint8_t last_flags_sent;

    // --- Phase 4: Data Buffers ---
    ReceiveBuffer recv_buf;
    SendBuffer send_buf;
    bool fin_sent;
    bool fin_rcvd;
    bool pending_fin_valid;
    uint32_t peer_fin_seq;
    uint32_t local_fin_seq;

    uint32_t generate_isn();
    void flush_send_buffer();
    void maybe_send_fin();
    uint32_t current_send_seq() const;

    bool disconnect_pending = false;

public:
    TcpConnection(RawSocket& sock, const std::string& s_ip, uint16_t s_port, const std::string& d_ip, uint16_t d_port);

    void parse_packet(const uint8_t* buffer, size_t length);

    void build_and_send_packet(uint8_t flags, const uint8_t* payload = nullptr, size_t payload_len = 0);
    void build_and_send_packet_explicit(uint8_t flags, uint32_t seq, uint32_t ack, const uint8_t* payload = nullptr, size_t payload_len = 0);

    void check_timeouts();

    // Application Layer Interface
    void connect();
    void listen();
    void disconnect();
    void send_data(const uint8_t* data, size_t len);
    size_t queued_bytes() const { return send_buf.queued_bytes(); }
    std::vector<uint8_t> receive_data();

    TcpState get_state() const { return state; }
};