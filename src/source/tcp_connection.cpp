#include <cstring>
#include <arpa/inet.h>
#include <random>
#include "../include/tcp_connection.h"
#include "../include/protocols.h"
#include "../include/send_buffer.h"
#include "../include/utils.h"
#include "../include/logger.h"

namespace {
constexpr int HANDSHAKE_RETRY_MS = 900;
constexpr int HANDSHAKE_GIVE_UP_MS = 7000;
constexpr int WINDOW_PROBE_MS = 900;
constexpr int FIN_RETRY_MS = 500;
constexpr int TEARDOWN_GIVE_UP_MS = 1800;
}

uint32_t TcpConnection::generate_isn() {
    std::random_device rd;
    std::mt19937 gen(rd());
    std::uniform_int_distribution<uint32_t> dis(0, 0xFFFFFFFF);
    return dis(gen);
}

TcpConnection::TcpConnection(RawSocket& sock, const std::string& s_ip, uint16_t s_port, const std::string& d_ip, uint16_t d_port)
    : socket(sock), state(TcpState::CLOSED),
      src_ip_str(s_ip), src_ip_raw(0), src_port(s_port),
      dest_ip_str(d_ip), dest_ip_raw(0), dest_port(d_port),
      local_isn(0), peer_mss(536), ip_id(0),
      phase_start{}, last_packet_sent_time{}, fin_sent(false) {
    inet_pton(AF_INET, src_ip_str.c_str(), &src_ip_raw);
    inet_pton(AF_INET, dest_ip_str.c_str(), &dest_ip_raw);

    local_isn = generate_isn();
    ip_id = generate_isn() & 0xFFFF;
}

void TcpConnection::connect() {
    state = TcpState::SYN_SENT;
    phase_start = std::chrono::steady_clock::now();
    build_and_send_packet(FLAG_SYN);
}

void TcpConnection::listen() {
    state = TcpState::LISTEN;
}

void TcpConnection::disconnect() {
    if (state == TcpState::ESTABLISHED || state == TcpState::CLOSE_WAIT) {
        disconnect_pending = true;
        maybe_send_fin();
    }
}

void TcpConnection::send_data(const uint8_t* data, size_t len) {
    send_buf.enqueue_data(data, len);
    flush_send_buffer();
}

std::vector<uint8_t> TcpConnection::receive_data() {
    return recv_buf.pull_ready_data();
}

void TcpConnection::flush_send_buffer() {
    if (state != TcpState::ESTABLISHED && state != TcpState::CLOSE_WAIT) return;

    auto packets = send_buf.get_packets_to_send();
    for (const auto& pkt : packets) {
        build_and_send_packet_explicit(FLAG_PSH | FLAG_ACK, pkt.seq, recv_buf.get_ack_num(),
                                       pkt.payload.data(), pkt.payload.size());
    }
}

uint32_t TcpConnection::current_send_seq() const {
    return send_buf.get_send_nxt() + (fin_sent ? 1 : 0);
}

void TcpConnection::maybe_send_fin() {
    if (!disconnect_pending || !send_buf.is_done() || fin_sent ||
        (state != TcpState::ESTABLISHED && state != TcpState::CLOSE_WAIT)) {
        return;
    }

    disconnect_pending = false;
    fin_sent = true;
    state = state == TcpState::ESTABLISHED ? TcpState::FIN_WAIT_1
                                           : TcpState::LAST_ACK;
    build_and_send_packet_explicit(FLAG_FIN | FLAG_ACK, send_buf.get_send_nxt(),
                                   recv_buf.get_ack_num());
    phase_start = std::chrono::steady_clock::now();
}

bool TcpConnection::is_for_this_connection(const Segment& segment) const {
    if (segment.tcp->dest != htons(src_port)) return false;
    if (state == TcpState::LISTEN) return (segment.flags & FLAG_MASK) == FLAG_SYN;
    return segment.ip->saddr == dest_ip_raw && segment.ip->daddr == src_ip_raw &&
           segment.tcp->source == htons(dest_port);
}

void TcpConnection::parse_packet(const uint8_t* buffer, size_t length) {
    Segment segment;
    if (!read_segment(buffer, length, segment)) return;
    if (!is_for_this_connection(segment) || !checksums_valid(segment)) return;

    packet_logger.log_packet(false, segment.ip->saddr, ntohs(segment.tcp->source),
                             segment.ip->daddr, ntohs(segment.tcp->dest),
                             segment.ip, segment.tcp, segment.payload_len, segment.mss);
    if (segment.mss > 0) peer_mss = static_cast<uint16_t>(segment.mss);

    if (segment.has(FLAG_RST)) {
        state = TcpState::CLOSED;
        return;
    }

    switch (state) {
        case TcpState::CLOSED:   break;
        case TcpState::LISTEN:   on_segment_in_listen(segment); break;
        case TcpState::SYN_SENT: on_segment_in_syn_sent(segment); break;
        case TcpState::SYN_RCVD: on_segment_in_syn_rcvd(segment); break;
        default:                 on_segment_in_open_connection(segment); break;
    }
}

void TcpConnection::on_segment_in_listen(const Segment& segment) {
    dest_ip_raw = segment.ip->saddr;
    dest_port = ntohs(segment.tcp->source);
    src_ip_raw = segment.ip->daddr;

    char text[INET_ADDRSTRLEN];
    dest_ip_str = inet_ntop(AF_INET, &dest_ip_raw, text, sizeof(text));
    src_ip_str = inet_ntop(AF_INET, &src_ip_raw, text, sizeof(text));

    recv_buf.init(segment.seq + 1);
    send_buf.init(local_isn + 1, peer_mss);
    state = TcpState::SYN_RCVD;
    phase_start = std::chrono::steady_clock::now();
    build_and_send_packet(FLAG_SYN | FLAG_ACK);
}

void TcpConnection::on_segment_in_syn_sent(const Segment& segment) {
    if (!segment.has(FLAG_SYN | FLAG_ACK) || segment.ack != local_isn + 1) return;

    recv_buf.init(segment.seq + 1);
    send_buf.init(local_isn + 1, peer_mss);
    state = TcpState::ESTABLISHED;
    build_and_send_packet(FLAG_ACK);
}

void TcpConnection::on_segment_in_syn_rcvd(const Segment& segment) {
    if (segment.has(FLAG_SYN)) { // SYN-ACK was lost
        build_and_send_packet(FLAG_SYN | FLAG_ACK);
        return;
    }
    if (!segment.has(FLAG_ACK) || segment.ack != local_isn + 1) return;

    state = TcpState::ESTABLISHED;
    on_segment_in_open_connection(segment); // may carry data too
}

void TcpConnection::on_segment_in_open_connection(const Segment& segment) {
    if (segment.has(FLAG_SYN | FLAG_ACK)) { // our ACK was lost
        build_and_send_packet(FLAG_ACK);
        return;
    }

    process_ack(segment);
    process_payload_and_fin(segment);

    flush_send_buffer();
    const bool fin_was_sent = fin_sent;
    maybe_send_fin();

    // the FIN already carried the ACK
    const bool needs_ack = segment.payload_len > 0 || segment.has(FLAG_FIN);
    const bool ack_already_sent = fin_sent && !fin_was_sent;
    if (needs_ack && !ack_already_sent) build_and_send_packet(FLAG_ACK);
}

void TcpConnection::process_ack(const Segment& segment) {
    const bool acks_our_fin = fin_sent && segment.ack == current_send_seq();
    const uint32_t send_max = send_buf.get_send_max();
    bool fast_retransmit = false;

    if (segment.has(FLAG_ACK)) {
        if (static_cast<int32_t>(segment.ack - send_max) <= 0) {
            fast_retransmit = send_buf.handle_ack(segment.ack, segment.window,
                                                  segment.payload_len, segment.flags);
        } else if (acks_our_fin) {
            // FIN is not in send_buf; the flag stops it counting as a dup ACK
            send_buf.handle_ack(send_max, segment.window, segment.payload_len,
                                segment.flags | FLAG_FIN);
        }
    }

    if (acks_our_fin) {
        if (state == TcpState::FIN_WAIT_1) state = TcpState::FIN_WAIT_2;
        else if (state == TcpState::CLOSING || state == TcpState::LAST_ACK) state = TcpState::CLOSED;
    }

    if (fast_retransmit) {
        const OutgoingSegment lost = send_buf.get_retransmission_segment();
        if (!lost.payload.empty()) {
            build_and_send_packet_explicit(FLAG_PSH | FLAG_ACK, lost.seq, recv_buf.get_ack_num(),
                                           lost.payload.data(), lost.payload.size());
        }
    }
}

void TcpConnection::process_payload_and_fin(const Segment& segment) {
    const bool had_fin = recv_buf.fin_received();
    recv_buf.add_segment(segment.seq, segment.payload, segment.payload_len);
    if (segment.has(FLAG_FIN)) {
        recv_buf.note_fin(segment.seq + static_cast<uint32_t>(segment.payload_len));
    }

    if (had_fin || !recv_buf.fin_received()) return;
    if (state == TcpState::ESTABLISHED) state = TcpState::CLOSE_WAIT;
    else if (state == TcpState::FIN_WAIT_1) state = TcpState::CLOSING;
    else if (state == TcpState::FIN_WAIT_2) state = TcpState::CLOSED;
}

void TcpConnection::build_and_send_packet(uint8_t flags, const uint8_t* payload, size_t payload_len) {
    const uint32_t seq = (flags & FLAG_SYN) ? local_isn : current_send_seq();
    build_and_send_packet_explicit(flags, seq, recv_buf.get_ack_num(), payload, payload_len);
}

void TcpConnection::build_and_send_packet_explicit(uint8_t flags, uint32_t seq, uint32_t ack, const uint8_t* payload, size_t payload_len) {
    bool has_syn = (flags & FLAG_SYN) != 0;
    size_t tcp_options_len = has_syn ? 4 : 0;
    size_t tcp_header_total_len = sizeof(tcp_header) + tcp_options_len;
    size_t total_packet_len = sizeof(ipv4_header) + tcp_header_total_len + payload_len;

    std::vector<uint8_t> packet_buf(total_packet_len, 0);
    uint8_t* packet = packet_buf.data();

    ipv4_header* ip_hdr = reinterpret_cast<ipv4_header*>(packet);
    ip_hdr->version_ihl = 0x45;
    ip_hdr->tot_len = htons(total_packet_len);

    if (ip_id == 0) ip_id = 1;
    ip_hdr->id = htons(ip_id++);
    ip_hdr->ttl = 64;
    ip_hdr->frag_off = htons(IP_DONT_FRAGMENT);
    ip_hdr->protocol = 6;
    ip_hdr->saddr = src_ip_raw;
    ip_hdr->daddr = dest_ip_raw;
    ip_hdr->check = calculate_checksum(ip_hdr, sizeof(ipv4_header));

    tcp_header* tcp_hdr = reinterpret_cast<tcp_header*>(packet + sizeof(ipv4_header));
    tcp_hdr->source = htons(src_port);
    tcp_hdr->dest = htons(dest_port);
    tcp_hdr->seq = htonl(seq);
    tcp_hdr->ack_seq = htonl(ack);

    uint8_t doff_words = tcp_header_total_len / 4;
    tcp_hdr->doff_res1 = (doff_words << 4);
    tcp_hdr->flags = flags;
    tcp_hdr->window = htons(RECEIVE_WINDOW);

    if (has_syn) {
        uint8_t* opt_ptr = packet + sizeof(ipv4_header) + sizeof(tcp_header);
        opt_ptr[0] = 2; opt_ptr[1] = 4;
        uint16_t mss_net = htons(LOCAL_MSS);
        std::memcpy(opt_ptr + 2, &mss_net, 2);
    }

    if (payload_len > 0 && payload != nullptr) {
        std::memcpy(packet + sizeof(ipv4_header) + tcp_header_total_len, payload, payload_len);
    }

    tcp_hdr->check = tcp_checksum(src_ip_raw, dest_ip_raw, tcp_hdr, tcp_header_total_len + payload_len);

    int mss_val = has_syn ? LOCAL_MSS : -1;
    packet_logger.log_packet(true, src_ip_raw, src_port, dest_ip_raw, dest_port, ip_hdr, tcp_hdr, payload_len, mss_val);

    socket.send_packet(packet, total_packet_len, dest_ip_str);

    last_packet_sent_time = std::chrono::steady_clock::now();
}

void TcpConnection::check_timeouts() {
    if (state == TcpState::CLOSED || state == TcpState::LISTEN) return;

    auto now = std::chrono::steady_clock::now();
    auto total_ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - phase_start).count();
    auto ms_since_last = std::chrono::duration_cast<std::chrono::milliseconds>(now - last_packet_sent_time).count();

    if (state == TcpState::SYN_SENT || state == TcpState::SYN_RCVD) {
        if (total_ms >= HANDSHAKE_GIVE_UP_MS) state = TcpState::CLOSED;
        else if (ms_since_last >= HANDSHAKE_RETRY_MS) {
            const uint8_t syn_flags = state == TcpState::SYN_SENT ? FLAG_SYN : FLAG_SYN | FLAG_ACK;
            build_and_send_packet_explicit(syn_flags, local_isn, recv_buf.get_ack_num());
        }
    }
    else if (state == TcpState::ESTABLISHED || state == TcpState::CLOSE_WAIT) {
        bool abort = false;
        if (send_buf.check_timeouts(abort)) flush_send_buffer();
        if (abort) state = TcpState::CLOSED;
        else if (send_buf.blocked_by_zero_window() && ms_since_last >= WINDOW_PROBE_MS) {
            // probe with an old seq so the peer resends its window
            build_and_send_packet_explicit(FLAG_ACK, send_buf.get_send_una() - 1, recv_buf.get_ack_num());
        }
    }
    else if (state == TcpState::FIN_WAIT_1 || state == TcpState::FIN_WAIT_2 || state == TcpState::LAST_ACK || state == TcpState::CLOSING) {
        if (total_ms >= TEARDOWN_GIVE_UP_MS) state = TcpState::CLOSED;
        else if ((state == TcpState::FIN_WAIT_1 || state == TcpState::LAST_ACK || state == TcpState::CLOSING) && ms_since_last >= FIN_RETRY_MS) {
            build_and_send_packet_explicit(FLAG_FIN | FLAG_ACK, send_buf.get_send_nxt(), recv_buf.get_ack_num());
        }
    }
}
