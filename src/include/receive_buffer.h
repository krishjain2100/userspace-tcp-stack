#pragma once
#include <cstdint>
#include <map>
#include <vector>
#include <cstddef>

struct SeqLess {
    bool operator()(uint32_t a, uint32_t b) const {
        return static_cast<int32_t>(a - b) < 0;
    }
};

class ReceiveBuffer {
private:
    uint32_t rcv_nxt; // The exact sequence number we expect to receive next
    uint32_t pending_fin_seq;
    bool pending_fin;
    bool received_fin;

    // T12 Requirement: Buffers out-of-order packets.
    // Sequence-number ordering must account for wraparound.
    std::map<uint32_t, std::vector<uint8_t>, SeqLess> out_of_order_buf;

    // T11 Requirement: Data that is perfectly ordered and ready for the HTTP application
    std::vector<uint8_t> in_order_data;

    void consume_pending_fin();

public:
    ReceiveBuffer();

    // Syncs the buffer to the Initial Sequence Number during the handshake
    void init(uint32_t isn_plus_one);

    // T11 & T12: Ingests raw payload, sorts it, and advances the ACK number if contiguous
    void add_segment(uint32_t seq, const uint8_t* payload, size_t len);

    void note_fin(uint32_t seq);
    bool fin_received() const { return received_fin; }

    // Returns the cumulative ACK number to place in outgoing TCP headers
    uint32_t get_ack_num() const;

    // HTTP layer calls this to pull ready data (and empties the queue)
    std::vector<uint8_t> pull_ready_data();
};