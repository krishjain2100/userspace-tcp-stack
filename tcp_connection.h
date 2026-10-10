#ifndef TCP_CONNECTION_H
#define TCP_CONNECTION_H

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
    FIN_WAIT_1,   // We sent a FIN, waiting for them to ACK it
    FIN_WAIT_2,   // They ACKed our FIN, now waiting for their FIN
    LAST_ACK      // Waiting for final teardown acknowledgment
};

class TcpConnection {
private:
    RawSocket& socket; // Reference to our Phase 2 socket engine
    TcpState state;

    // --- The 4-Tuple (Requirement T5: Connection Filtering) ---
    std::string src_ip_str;
    uint32_t    src_ip_raw;
    uint16_t    src_port;

    std::string dest_ip_str;
    uint32_t    dest_ip_raw;
    uint16_t    dest_port;

    // --- Sequence & Acknowledgment Tracking ---
    uint32_t seq_num; 
    uint32_t ack_num;

    // --- Connection Parameters ---
    const uint16_t our_mss = 1460;
    uint16_t peer_mss; 
    uint16_t ip_id;    

    // --- Handshake Timers (Requirement T7) ---
    std::chrono::steady_clock::time_point handshake_start_time;
    std::chrono::steady_clock::time_point last_packet_sent_time;
    uint8_t last_flags_sent; 

    // --- Phase 4: Data Buffers (Requirements T10, T11, T12, T14) ---
    ReceiveBuffer recv_buf;
    SendBuffer send_buf;

    // Internal helper to generate the Initial Sequence Number (T6)
    uint32_t generate_isn();

    // Sends buffered data if the congestion/peer window allows it
    void flush_send_buffer();

    bool disconnect_pending = false;

public:
    TcpConnection(RawSocket& sock, const std::string& s_ip, uint16_t s_port, 
                  const std::string& d_ip, uint16_t d_port);

    void connect();
    void listen();
    void disconnect();

    void parse_packet(const uint8_t* buffer, size_t length);

    // Standard control packet builder (wraps the explicit one using internal state)
    void build_and_send_packet(uint8_t flags, const uint8_t* payload = nullptr, size_t payload_len = 0);
    
    // Explicit data packet builder (allows sliding windows to override seq/ack numbers)
    void build_and_send_packet_explicit(uint8_t flags, uint32_t seq, uint32_t ack, const uint8_t* payload = nullptr, size_t payload_len = 0);

    void check_timeouts();
    
    // Application Layer Interface
    void send_data(const uint8_t* data, size_t len);
    std::vector<uint8_t> receive_data();

    TcpState get_state() const { return state; }
};

#endif // TCP_CONNECTION_H