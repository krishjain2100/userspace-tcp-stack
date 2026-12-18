// two TcpConnections over a fake 10 Mbit/s, 20 ms link
#include <deque>
#include <functional>
#include <memory>
#include <vector>

#include "../src/include/tcp_connection.h"
#include "check.h"

long long simulated_us = 1000000;

namespace {
constexpr long long DELAY_US = 10000;
constexpr double US_PER_BYTE = 0.8;

struct Packet { long long arrival; std::vector<uint8_t> bytes; };

RawSocket* client_socket;
std::deque<Packet> to_client, to_server;
std::function<bool(const std::vector<uint8_t>&)> drop_from_client, drop_from_server;
long long link_free_at;
size_t queue_limit; // packets, 0 = unlimited

size_t payload_size(const std::vector<uint8_t>& p) { return p.size() - 20 - (p[32] >> 4) * 4; }
}

// stands in for raw_socket.cpp
RawSocket::RawSocket() : sock_fd(-1) {}
RawSocket::~RawSocket() {}
bool RawSocket::open_socket() { return true; }
ssize_t RawSocket::receive_packet(void*, size_t, std::string&) { return -1; }
ssize_t RawSocket::send_packet(const void* data, size_t length, const std::string&) {
    const auto* begin = static_cast<const uint8_t*>(data);
    std::vector<uint8_t> packet(begin, begin + length);
    if (this == client_socket) {
        if (!drop_from_client || !drop_from_client(packet)) {
            to_server.push_back({simulated_us + DELAY_US, packet});
        }
        return length;
    }
    const long long start = std::max(link_free_at, simulated_us);
    const bool queue_full = queue_limit && start - simulated_us > queue_limit * 1500 * US_PER_BYTE;
    if (queue_full || (drop_from_server && drop_from_server(packet))) return length;
    link_free_at = start + static_cast<long long>(length * US_PER_BYTE);
    to_client.push_back({link_free_at + DELAY_US, packet});
    return length;
}

namespace {
struct Link {
    RawSocket a, b;
    TcpConnection client{a, "10.0.0.1", 62000, "10.0.0.2", 8080};
    TcpConnection server{b, "0.0.0.0", 8080, "0.0.0.0", 0};

    Link() {
        client_socket = &a;
        to_client.clear();
        to_server.clear();
        drop_from_client = drop_from_server = nullptr;
        link_free_at = 0;
        queue_limit = 0;
    }
    static void deliver(std::deque<Packet>& queue, TcpConnection& target) {
        while (!queue.empty() && queue.front().arrival <= simulated_us) {
            const Packet packet = queue.front();
            queue.pop_front();
            target.parse_packet(packet.bytes.data(), packet.bytes.size());
        }
    }
    // false if it takes longer than the limit
    bool run(double limit_seconds, const std::function<bool()>& done) {
        const long long end = simulated_us + static_cast<long long>(limit_seconds * 1e6);
        while (!done()) {
            if (simulated_us >= end) return false;
            simulated_us += 100;
            deliver(to_client, client);
            deliver(to_server, server);
            client.check_timeouts();
            server.check_timeouts();
        }
        return true;
    }
    bool open() {
        server.listen();
        client.connect();
        return run(10, [&] { return client.get_state() == TcpState::ESTABLISHED &&
                                    server.get_state() == TcpState::ESTABLISHED; });
    }
};

void transfer(const char* name, double limit_seconds, const std::function<void()>& impair) {
    Link link;
    CHECK(link.open());
    impair();
    std::vector<uint8_t> data(1000000), received;
    for (size_t i = 0; i < data.size(); ++i) data[i] = static_cast<uint8_t>(i * 31 + i / 251);

    const long long start = simulated_us;
    link.server.send_data(data.data(), data.size());
    CHECK(link.run(limit_seconds, [&] {
        const auto part = link.client.receive_data();
        received.insert(received.end(), part.begin(), part.end());
        return received.size() >= data.size();
    }));
    CHECK(received == data);
    std::printf("  %-24s %6.2fs\n", name, (simulated_us - start) / 1e6);

    link.server.disconnect();
    CHECK(link.run(5, [&] { return link.client.get_state() == TcpState::CLOSE_WAIT; }));
    link.client.disconnect();
    CHECK(link.run(5, [&] { return link.client.get_state() == TcpState::CLOSED &&
                                   link.server.get_state() == TcpState::CLOSED; }));
}

std::function<void()> random_loss(double probability) {
    return [=] {
        auto rng = std::make_shared<std::mt19937>(1);
        drop_from_server = [=](const std::vector<uint8_t>& p) {
            return payload_size(p) > 0 && (*rng)() / 4294967296.0 < probability;
        };
    };
}

std::function<void()> burst_loss(int count) {
    return [=] {
        auto sent = std::make_shared<int>(0);
        drop_from_server = [=](const std::vector<uint8_t>& p) {
            if (payload_size(p) == 0) return false;
            ++*sent;
            return *sent >= 200 && *sent < 200 + count;
        };
    };
}

void test_handshake_retries_and_gives_up() {
    Link link;
    int syns = 0;
    drop_from_client = [&](const std::vector<uint8_t>&) { return ++syns <= 2; };
    CHECK(link.open());

    Link dead;
    drop_from_client = [](const std::vector<uint8_t>&) { return true; };
    dead.client.connect();
    CHECK(!dead.run(6, [&] { return dead.client.get_state() == TcpState::CLOSED; }));
    CHECK(dead.run(2, [&] { return dead.client.get_state() == TcpState::CLOSED; }));
}

void test_repeated_fin_is_acknowledged() {
    Link link;
    CHECK(link.open());
    int acks = 0;
    drop_from_client = [&](const std::vector<uint8_t>&) { return ++acks == 1; };
    link.server.disconnect();
    CHECK(link.run(1.7, [&] { return link.server.get_state() == TcpState::FIN_WAIT_2; }));
}

void test_corrupt_packets_are_dropped() {
    Link link;
    CHECK(link.open());
    const uint8_t byte = 'x';
    link.server.send_data(&byte, 1);
    to_client.back().bytes.back() ^= 0xFF;
    simulated_us += 50000;
    Link::deliver(to_client, link.client);
    CHECK(link.client.receive_data().empty());
}
}

int main() {
    // limits are about 2x the slowest of 20 loss patterns
    transfer("no loss", 2, [] {});
    transfer("burst of 20 lost", 3, burst_loss(20));
    transfer("random loss 2%", 11, random_loss(0.02));
    transfer("random loss 5%", 30, random_loss(0.05));
    transfer("10-packet queue", 3, [] { queue_limit = 10; });
    test_handshake_retries_and_gives_up();
    test_repeated_fin_is_acknowledged();
    test_corrupt_packets_are_dropped();
    return test_result("TCP simulation");
}
