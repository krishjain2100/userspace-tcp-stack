#include <cstdlib>
#include <cstring>
#include <string>
#include <arpa/inet.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../src/include/http_request_handler.h"
#include "../src/include/http_response_parser.h"
#include "../src/include/protocols.h"
#include "../src/include/receive_buffer.h"
#include "../src/include/segment.h"
#include "../src/include/send_buffer.h"
#include "../src/include/url.h"
#include "../src/include/utils.h"
#include "check.h"

static std::vector<uint8_t> bytes(const std::string& s) { return {s.begin(), s.end()}; }
static std::string text(const std::vector<uint8_t>& v) { return {v.begin(), v.end()}; }

static void test_url() {
    Url u;
    CHECK(parse_url("http://example.com", u) && u.host == "example.com" && u.port == 80 && u.path == "/");
    CHECK(parse_url("HTTP://h:080/a:b?q=1", u) && u.port == 80 && u.host_header == "h:080" && u.path == "/a:b?q=1");
    CHECK(parse_url("http://h?q=1", u) && u.path == "/?q=1");
    for (const char* bad : {"", "h", "https://h/", "http://", "http:///x", "http://:80/", "http://h:/x",
                            "http://h:abc/x", "http://h:80x/", "http://h:0/", "http://h:65536/",
                            "http://h:99999999999999999999999/"}) {
        CHECK(!parse_url(bad, u));
    }
}

struct Parsed { bool complete, failed; int code; std::string body; };

// piece = bytes per feed()
static Parsed parse(const std::string& raw, size_t piece, bool close) {
    ResponseParser p;
    std::string body;
    for (size_t i = 0; i < raw.size(); i += piece) {
        p.feed(bytes(raw.substr(i, piece)));
        body += text(p.take_body());
    }
    if (close) p.connection_closed();
    return {p.complete(), p.failed(), p.status_code(), body};
}

static void test_response_parser() {
    const std::string ok = "HTTP/1.1 200 OK\r\n";
    for (size_t piece : {1, 2, 7, 100000}) {
        Parsed r = parse(ok + "content-LENGTH: 5\r\n\r\nhelloEXTRA", piece, false);
        CHECK(r.complete && r.code == 200 && r.body == "hello");
        r = parse(ok + "transfer-encoding: Chunked\r\n\r\n5;ext=1\r\nhello\r\nA\r\n0123456789\r\n0\r\nT: x\r\n\r\n", piece, false);
        CHECK(r.complete && r.body == "hello0123456789");
        r = parse(ok + "\r\nuntil close", piece, false);
        CHECK(!r.complete && !r.failed && r.body == "until close");
        CHECK(parse(ok + "\r\nuntil close", piece, true).complete);
        r = parse("HTTP/1.1 100 Continue\r\n\r\nHTTP/1.1 404 Not Found\r\nContent-Length: 2\r\n\r\nno", piece, true);
        CHECK(r.complete && r.code == 404 && r.body == "no");
    }
    CHECK(parse(ok + "Content-Length: 0\r\n\r\n", 100, false).complete);
    CHECK(parse("HTTP/1.1 204 No Content\r\n\r\n", 100, false).complete);
    CHECK(parse(ok + "Content-Length: 9\r\n\r\nshort", 100, true).failed);
    CHECK(parse(ok + "Transfer-Encoding: chunked\r\n\r\n5\r\nhel", 100, true).failed);
    CHECK(parse(ok + "Transfer-Encoding: chunked\r\n\r\n-5\r\nhello\r\n", 100, false).failed);
    CHECK(!parse(ok + "Transfer-Encoding: chunked\r\n\r\nffffffffffffffff\r\nhello\r\n", 100, false).complete);
    CHECK(parse(ok + "Content-Length: 99999999999999999999999\r\n\r\n", 100, false).failed);
    CHECK(parse("garbage\r\n\r\n", 100, false).failed);
    CHECK(parse(ok, 100, true).failed);
    CHECK(parse(std::string(20000, 'x'), 1000, false).failed);
}

static void test_request_handler() {
    char dir[] = "/tmp/http_unit_XXXXXX";
    CHECK(mkdtemp(dir) != nullptr);
    const std::string root = dir;
    mkdir((root + "/sub").c_str(), 0755);
    mkdir((root + "/empty").c_str(), 0755);
    std::ofstream(root + "/a.TXT") << "hello";
    std::ofstream(root + "/sub/index.html") << "<p>";

    const auto status = [&](const std::string& line) { return handle_request(line, root).status; };
    CHECK(status("GET /a.TXT HTTP/1.1") == 200);
    CHECK(status("GET /a.TXT?x=/../ HTTP/1.0") == 200);
    CHECK(status("GET /sub HTTP/1.1") == 200);
    CHECK(status("GET /sub/ HTTP/1.1") == 200);
    for (const char* line : {"", "GET", "GET /", "GET  / HTTP/1.1", "GET  HTTP/1.1", "GET / HTTP/1.1 x",
                             "GET a HTTP/1.1", "GET / HTTP/11", "GET / http/1.1", " / HTTP/1.1"}) {
        CHECK(status(line) == 400);
    }
    CHECK(status("POST /../x HTTP/1.1") == 501); // method is checked first
    CHECK(status("get / HTTP/1.1") == 501);
    CHECK(status("GET /../x HTTP/1.1") == 403);
    CHECK(status("GET /sub/.. HTTP/1.1") == 403);
    CHECK(status("GET /..a HTTP/1.1") == 404);   // not a ".." segment
    CHECK(status("GET /none HTTP/1.1") == 404);
    CHECK(status("GET /empty HTTP/1.1") == 404);
    CHECK(status("GET /a.TXT/ HTTP/1.1") == 404);

    HttpResponse get = handle_request("GET /a.TXT HTTP/1.1", root);
    HttpResponse head = handle_request("HEAD /a.TXT HTTP/1.1", root);
    CHECK(get.file.is_open() && !head.file.is_open() && get.head == head.head);
    CHECK(get.head == "HTTP/1.1 200 OK\r\nContent-Length: 5\r\nContent-Type: text/plain\r\nConnection: close\r\n\r\n");
    get = handle_request("GET /none HTTP/1.1", root);
    head = handle_request("HEAD /none HTTP/1.1", root);
    CHECK(!get.body.empty() && head.body.empty() && get.head == head.head);
    CHECK(get.head.find("Content-Length: " + std::to_string(get.body.size())) != std::string::npos);
    CHECK(get_content_type("/a.b/file") == "application/octet-stream");
    CHECK(get_content_type("/x.JPeG") == "image/jpeg");

    for (const char* f : {"/a.TXT", "/sub/index.html"}) unlink((root + f).c_str());
    for (const char* d : {"/sub", "/empty", ""}) rmdir((root + d).c_str());
}

static void test_receive_buffer() {
    const uint32_t start = 0xFFFFFFFA; // wraps past 0
    const std::string data = "0123456789ABCDEF";
    const auto add = [&](ReceiveBuffer& b, size_t at, size_t len) {
        b.add_segment(start + at, reinterpret_cast<const uint8_t*>(data.data()) + at, len);
    };
    ReceiveBuffer b;
    b.init(start);
    b.note_fin(start + 16);
    add(b, 10, 6);                     // out of order
    add(b, 4, 4);
    CHECK(b.get_ack_num() == start && b.pull_ready_data().empty());
    add(b, 0, 5);                      // overlaps the next one
    CHECK(b.get_ack_num() == start + 8 && !b.fin_received());
    add(b, 0, 5);                      // duplicate
    add(b, 6, 6);                      // fills the gap
    CHECK(b.fin_received() && b.get_ack_num() == start + 17);
    CHECK(text(b.pull_ready_data()) == data && b.pull_ready_data().empty());
}

static void test_send_buffer() {
    const std::vector<uint8_t> data(100000);
    SendBuffer b;
    b.init(1000, 1460);
    b.enqueue_data(data.data(), data.size());
    CHECK(b.get_packets_to_send().size() == 1);
    for (int i = 0; i < 8; ++i) {
        b.handle_ack(b.get_send_nxt(), 30000, 0, FLAG_ACK);
        b.get_packets_to_send();
    }
    const uint32_t una = b.get_send_una();
    for (int i = 1; i <= 3; ++i) CHECK(!b.handle_ack(una, 30000 + i, 0, FLAG_ACK)); // window updates
    CHECK(!b.handle_ack(una, 30003, 0, FLAG_ACK));
    CHECK(!b.handle_ack(una, 30003, 0, FLAG_ACK));
    CHECK(b.handle_ack(una, 30003, 0, FLAG_ACK)); // 3rd dup ACK
    CHECK(b.get_retransmission_segment().seq == una);

    SendBuffer tiny; // window smaller than one segment
    tiny.init(1, 1460);
    tiny.handle_ack(1, 100, 0, FLAG_ACK);
    tiny.enqueue_data(data.data(), data.size());
    const auto packets = tiny.get_packets_to_send();
    CHECK(packets.size() == 1 && packets[0].payload.size() == 100);
    tiny.handle_ack(101, 0, 0, FLAG_ACK);
    CHECK(tiny.get_packets_to_send().empty() && tiny.blocked_by_zero_window());
}

static void test_checksum() {
    // example from RFC 1071
    const uint8_t data[] = {0x00, 0x01, 0xf2, 0x03, 0xf4, 0xf5, 0xf6, 0xf7};
    const uint16_t sum = calculate_checksum(data, sizeof(data));
    const uint8_t* raw = reinterpret_cast<const uint8_t*>(&sum);
    CHECK(raw[0] == 0x22 && raw[1] == 0x0d);
}

// options length must be a multiple of 4
static std::vector<uint8_t> make_packet(uint8_t flags, const std::vector<uint8_t>& options,
                                        const std::string& payload) {
    std::vector<uint8_t> packet(40 + options.size() + payload.size());
    auto* ip = reinterpret_cast<ipv4_header*>(packet.data());
    auto* tcp = reinterpret_cast<tcp_header*>(packet.data() + 20);
    std::copy(options.begin(), options.end(), packet.begin() + 40);
    std::copy(payload.begin(), payload.end(), packet.begin() + 40 + options.size());
    ip->version_ihl = 0x45;
    ip->protocol = 6;
    ip->tot_len = htons(packet.size());
    ip->saddr = htonl(0x0A000001);
    ip->daddr = htonl(0x0A000002);
    ip->check = calculate_checksum(ip, 20);
    tcp->seq = htonl(0x01020304);
    tcp->doff_res1 = ((20 + options.size()) / 4) << 4;
    tcp->flags = flags;
    tcp->check = tcp_checksum(ip->saddr, ip->daddr, tcp, packet.size() - 20);
    return packet;
}

static void test_segment() {
    Segment s;
    auto packet = make_packet(FLAG_PSH | FLAG_ACK, {}, "odd");
    packet.resize(packet.size() + 6); // padding after the packet
    CHECK(read_segment(packet.data(), packet.size(), s) && checksums_valid(s));
    CHECK(s.seq == 0x01020304 && s.mss == -1);
    CHECK(std::string(reinterpret_cast<const char*>(s.payload), s.payload_len) == "odd");
    CHECK(s.has(FLAG_ACK) && !s.has(FLAG_SYN | FLAG_ACK));
    for (size_t i : {8, 15, 24, 42}) { // ttl, saddr, seq, payload
        auto corrupt = packet;
        corrupt[i] ^= 1;
        CHECK(read_segment(corrupt.data(), corrupt.size(), s) && !checksums_valid(s));
    }
    auto merged = make_packet(FLAG_ACK, {}, "merged by GRO"); // 10.0.0.1 + 10.0.0.2 + protocol + length
    reinterpret_cast<tcp_header*>(merged.data() + 20)->check = htons(0x0A00 + 1 + 0x0A00 + 2 + 6 + 33);
    CHECK(read_segment(merged.data(), merged.size(), s) && checksums_valid(s));
    merged[37] ^= 1;
    CHECK(read_segment(merged.data(), merged.size(), s) && !checksums_valid(s));
    CHECK(!read_segment(packet.data(), 42, s));          // truncated
    for (uint8_t offset : {0x40, 0xF0}) {                // header too short / too long
        auto bad = packet;
        bad[32] = offset;
        CHECK(!read_segment(bad.data(), bad.size(), s));
    }
    const auto mss = [&](uint8_t flags, const std::vector<uint8_t>& options) {
        const auto p = make_packet(flags, options, "");
        CHECK(read_segment(p.data(), p.size(), s) && checksums_valid(s));
        return s.mss;
    };
    CHECK(mss(FLAG_SYN, {2, 4, 0x05, 0xB4}) == 1460);
    CHECK(mss(FLAG_SYN, {1, 3, 3, 7, 4, 2, 1, 2, 4, 0x02, 0x18, 0}) == 536); // after other options
    CHECK(mss(FLAG_ACK, {2, 4, 0x05, 0xB4}) == -1);      // only valid on a SYN
    CHECK(mss(FLAG_SYN, {0, 2, 4, 5}) == -1);            // after end of options
    CHECK(mss(FLAG_SYN, {8, 0, 2, 4}) == -1);            // zero length
    CHECK(mss(FLAG_SYN, {1, 1, 2, 4}) == -1);            // cut off
    CHECK(mss(FLAG_SYN, {1, 1, 1, 2}) == -1);
}

int main() {
    test_segment();
    test_url();
    test_response_parser();
    test_request_handler();
    test_receive_buffer();
    test_send_buffer();
    test_checksum();
    return test_result("unit tests");
}
