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
    uint32_t rcv_nxt; // next expected seq
    uint32_t pending_fin_seq;
    bool pending_fin;
    bool received_fin;

    std::map<uint32_t, std::vector<uint8_t>, SeqLess> out_of_order_buf;

    std::vector<uint8_t> in_order_data;

    void consume_pending_fin();

public:
    ReceiveBuffer();

    void init(uint32_t isn_plus_one);

    void add_segment(uint32_t seq, const uint8_t* payload, size_t len);

    void note_fin(uint32_t seq);
    bool fin_received() const { return received_fin; }

    uint32_t get_ack_num() const;

    std::vector<uint8_t> pull_ready_data();
};
