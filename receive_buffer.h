#ifndef RECEIVE_BUFFER_H
#define RECEIVE_BUFFER_H

#include <cstdint>
#include <map>
#include <vector>
#include <cstddef>

class ReceiveBuffer {
private:
    uint32_t rcv_nxt; // The exact sequence number we expect to receive next
    
    // T12 Requirement: Buffers out-of-order packets. 
    // std::map automatically sorts them by sequence number.
    std::map<uint32_t, std::vector<uint8_t>> out_of_order_buf; 
    
    // T11 Requirement: Data that is perfectly ordered and ready for the HTTP application
    std::vector<uint8_t> in_order_data; 

public:
    ReceiveBuffer();

    // Syncs the buffer to the Initial Sequence Number during the handshake
    void init(uint32_t isn_plus_one);

    // T11 & T12: Ingests raw payload, sorts it, and advances the ACK number if contiguous
    void add_segment(uint32_t seq, const uint8_t* payload, size_t len);

    // Returns the cumulative ACK number to place in outgoing TCP headers
    uint32_t get_ack_num() const;

    // HTTP layer calls this to pull ready data (and empties the queue)
    std::vector<uint8_t> pull_ready_data();
};

#endif // RECEIVE_BUFFER_H