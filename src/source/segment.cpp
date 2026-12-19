#include <cstring>
#include <vector>
#include <arpa/inet.h>

#include "../include/segment.h"
#include "../include/utils.h"

namespace {
constexpr uint8_t OPTION_END = 0;
constexpr uint8_t OPTION_NOP = 1;
constexpr uint8_t OPTION_MSS = 2;
constexpr size_t MSS_OPTION_LEN = 4;

size_t ip_header_length(const ipv4_header* ip) { return (ip->version_ihl & 0x0F) * 4; }
size_t tcp_header_length(const tcp_header* tcp) { return (tcp->doff_res1 >> 4) * 4; }

int find_mss_option(const uint8_t* options, size_t length) {
    int mss = -1;
    size_t pos = 0;
    while (pos < length && options[pos] != OPTION_END) {
        if (options[pos] == OPTION_NOP) {
            ++pos;
            continue;
        }
        // kind, length, data
        if (pos + 1 >= length) break;
        const size_t option_len = options[pos + 1];
        if (option_len == 0) break;
        if (options[pos] == OPTION_MSS && option_len == MSS_OPTION_LEN && pos + MSS_OPTION_LEN <= length) {
            mss = options[pos + 2] << 8 | options[pos + 3];
        }
        pos += option_len;
    }
    return mss;
}
}

static tcp_pseudo_header make_pseudo_header(uint32_t src_ip, uint32_t dest_ip, size_t length) {
    tcp_pseudo_header pseudo;
    pseudo.saddr = src_ip;
    pseudo.daddr = dest_ip;
    pseudo.reserved = 0;
    pseudo.protocol = 6;
    pseudo.tcp_length = htons(static_cast<uint16_t>(length));
    return pseudo;
}

uint16_t tcp_checksum(uint32_t src_ip, uint32_t dest_ip, const void* tcp, size_t length) {
    const tcp_pseudo_header pseudo = make_pseudo_header(src_ip, dest_ip, length);
    std::vector<uint8_t> data(sizeof(pseudo) + length);
    std::memcpy(data.data(), &pseudo, sizeof(pseudo));
    std::memcpy(data.data() + sizeof(pseudo), tcp, length);
    return calculate_checksum(data.data(), data.size());
}

bool read_segment(const uint8_t* packet, size_t length, Segment& segment) {
    if (length < sizeof(ipv4_header) + sizeof(tcp_header)) return false;

    const auto* ip = reinterpret_cast<const ipv4_header*>(packet);
    const size_t ip_len = ip_header_length(ip);
    const size_t total_len = ntohs(ip->tot_len);
    if ((ip->version_ihl >> 4) != 4 || ip->protocol != 6) return false;
    if (ip_len < sizeof(ipv4_header)) return false;
    if (total_len > length || total_len < ip_len + sizeof(tcp_header)) return false;

    const auto* tcp = reinterpret_cast<const tcp_header*>(packet + ip_len);
    const size_t tcp_len = tcp_header_length(tcp);
    if (tcp_len < sizeof(tcp_header) || tcp_len > total_len - ip_len) return false;

    segment.ip = ip;
    segment.tcp = tcp;
    segment.payload = packet + ip_len + tcp_len;
    segment.payload_len = total_len - ip_len - tcp_len;
    segment.seq = ntohl(tcp->seq);
    segment.ack = ntohl(tcp->ack_seq);
    segment.window = ntohs(tcp->window);
    segment.flags = tcp->flags;
    segment.mss = -1;
    if (segment.has(FLAG_SYN)) {
        segment.mss = find_mss_option(packet + ip_len + sizeof(tcp_header), tcp_len - sizeof(tcp_header));
    }
    return true;
}

bool checksums_valid(const Segment& segment) {
    const uint32_t src = segment.ip->saddr, dest = segment.ip->daddr;
    const size_t tcp_total = tcp_header_length(segment.tcp) + segment.payload_len;
    if (calculate_checksum(segment.ip, ip_header_length(segment.ip)) != 0) return false;
    if (tcp_checksum(src, dest, segment.tcp, tcp_total) == 0) return true;

    // when Linux merges packets (GRO) it leaves only the pseudo-header sum here
    const tcp_pseudo_header pseudo = make_pseudo_header(src, dest, tcp_total);
    return segment.tcp->check == static_cast<uint16_t>(~calculate_checksum(&pseudo, sizeof(pseudo)));
}
