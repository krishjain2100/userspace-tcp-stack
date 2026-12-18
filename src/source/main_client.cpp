#include <chrono>
#include <fstream>
#include <iostream>
#include <random>
#include <string>
#include <vector>
#include <arpa/inet.h>
#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include "../include/http_response_parser.h"
#include "../include/logger.h"
#include "../include/raw_socket.h"
#include "../include/tcp_connection.h"
#include "../include/url.h"

namespace {
constexpr auto IDLE_TIMEOUT = std::chrono::seconds(10);
constexpr int POLL_MS = 10;

struct Options {
    std::string url;
    std::string out_file;
    std::string log_file;
};

int fail(const std::string& message) {
    std::cerr << "run-client: " << message << "\n";
    return 2;
}

Options parse_options(int argc, char* argv[]) {
    Options options;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--log" && i + 1 < argc) options.log_file = argv[++i];
        else if (arg == "-o" && i + 1 < argc) options.out_file = argv[++i];
        else if (options.url.empty()) options.url = arg;
    }
    return options;
}

std::string resolve_hostname(const std::string& hostname) {
    struct addrinfo hints = {}, *result;
    hints.ai_family = AF_INET;
    if (getaddrinfo(hostname.c_str(), nullptr, &hints, &result) != 0) return "";

    const auto* address = reinterpret_cast<const struct sockaddr_in*>(result->ai_addr);
    char text[INET_ADDRSTRLEN];
    inet_ntop(AF_INET, &address->sin_addr, text, sizeof(text));
    freeaddrinfo(result);
    return text;
}

// connect() on UDP sends nothing, just picks the route
std::string get_local_ip_for_target(const std::string& target_ip, uint16_t target_port) {
    const int sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (sock < 0) return "";

    struct sockaddr_in target = {};
    target.sin_family = AF_INET;
    target.sin_port = htons(target_port);
    inet_pton(AF_INET, target_ip.c_str(), &target.sin_addr);

    struct sockaddr_in local = {};
    socklen_t local_size = sizeof(local);
    const bool ok =
        connect(sock, reinterpret_cast<const struct sockaddr*>(&target), sizeof(target)) == 0 &&
        getsockname(sock, reinterpret_cast<struct sockaddr*>(&local), &local_size) == 0;
    close(sock);
    if (!ok) return "";

    char text[INET_ADDRSTRLEN];
    inet_ntop(AF_INET, &local.sin_addr, text, sizeof(text));
    return text;
}

// above the kernel's ephemeral range
uint16_t random_source_port() {
    std::random_device device;
    return std::uniform_int_distribution<uint16_t>(61000, 65535)(device);
}

void receive_packet(RawSocket& raw_socket, TcpConnection& connection) {
    struct pollfd pfd = {raw_socket.get_fd(), POLLIN, 0};
    if (poll(&pfd, 1, POLL_MS) <= 0 || !(pfd.revents & POLLIN)) return;

    uint8_t packet[65536];
    std::string source_ip;
    const ssize_t length = raw_socket.receive_packet(packet, sizeof(packet), source_ip);
    if (length > 0) connection.parse_packet(packet, static_cast<size_t>(length));
}

int download(RawSocket& raw_socket, TcpConnection& connection, const Url& url,
             const std::string& out_file) {
    ResponseParser response;
    std::ofstream file;
    std::ostream& output = out_file.empty() ? std::cout : file;
    bool request_sent = false;
    bool output_ready = false;
    auto last_receive_time = std::chrono::steady_clock::now();

    connection.connect();
    while (connection.get_state() != TcpState::CLOSED) {
        receive_packet(raw_socket, connection);
        connection.check_timeouts();

        const TcpState state = connection.get_state();
        const bool is_open = state == TcpState::ESTABLISHED || state == TcpState::CLOSE_WAIT;
        if (!is_open || response.complete()) continue;

        const auto now = std::chrono::steady_clock::now();
        if (!request_sent) {
            const std::string request = "GET " + url.path + " HTTP/1.1\r\n"
                                        "Host: " + url.host_header + "\r\n"
                                        "Connection: close\r\n\r\n";
            connection.send_data(reinterpret_cast<const uint8_t*>(request.data()), request.size());
            request_sent = true;
            last_receive_time = now;
        }

        const std::vector<uint8_t> data = connection.receive_data();
        if (!data.empty()) {
            last_receive_time = now;
            response.feed(data);
        } else if (now - last_receive_time >= IDLE_TIMEOUT) {
            return fail("timed out waiting for data");
        }
        if (state == TcpState::CLOSE_WAIT) response.connection_closed();

        if (response.headers_done() && !output_ready) {
            std::cerr << response.status_line() << "\n";
            if (!out_file.empty()) {
                file.open(out_file, std::ios::binary);
                if (!file.is_open()) return fail("cannot open " + out_file);
            }
            output_ready = true;
        }

        const std::vector<uint8_t> body = response.take_body();
        output.write(reinterpret_cast<const char*>(body.data()),
                     static_cast<std::streamsize>(body.size()));
        if (response.complete()) output.flush();
        if (!output) return fail("cannot write output");
        if (response.failed()) return fail(response.error());

        if (response.complete()) connection.disconnect();
    }

    if (!response.complete()) return fail("connection refused, reset or timed out");
    return response.status_code() >= 200 && response.status_code() < 300 ? 0 : 1;
}
}

int main(int argc, char* argv[]) {
    const Options options = parse_options(argc, argv);
    if (options.url.empty()) return fail("usage: run-client URL [-o OUTFILE] [--log LOGFILE]");
    if (!options.log_file.empty()) packet_logger.open(options.log_file);

    Url url;
    if (!parse_url(options.url, url)) return fail("invalid URL: " + options.url);

    const std::string server_ip = resolve_hostname(url.host);
    if (server_ip.empty()) return fail("cannot resolve host '" + url.host + "'");
    const std::string client_ip = get_local_ip_for_target(server_ip, url.port);
    if (client_ip.empty()) return fail("no route to " + server_ip);

    RawSocket raw_socket;
    if (!raw_socket.open_socket()) return 2;

    TcpConnection connection(raw_socket, client_ip, random_source_port(), server_ip, url.port);
    return download(raw_socket, connection, url, options.out_file);
}
