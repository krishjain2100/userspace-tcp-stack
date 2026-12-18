#include <algorithm>
#include <chrono>
#include <iostream>
#include <string>
#include <vector>
#include <poll.h>

#include "../include/http_request_handler.h"
#include "../include/logger.h"
#include "../include/raw_socket.h"
#include "../include/tcp_connection.h"

namespace {
constexpr auto REQUEST_TIMEOUT = std::chrono::seconds(10);
constexpr size_t MAX_REQUEST_HEAD = 16384;
constexpr size_t MAX_QUEUED_BYTES = 256 * 1024;
constexpr size_t FILE_CHUNK_BYTES = 16384;
constexpr int POLL_MS = 10;

struct Options {
    uint16_t port = 8080;
    std::string docroot = "./www";
    std::string log_file;
};

bool parse_options(int argc, char* argv[], Options& options) {
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        const bool has_value = i + 1 < argc;
        if (arg == "-p" && has_value) {
            try {
                const int port = std::stoi(argv[++i]);
                if (port <= 0 || port > 65535) return false;
                options.port = static_cast<uint16_t>(port);
            } catch (...) {
                return false;
            }
        }
        else if (arg == "-d" && has_value) options.docroot = argv[++i];
        else if (arg == "--log" && has_value) options.log_file = argv[++i];
    }
    return true;
}

class Session {
public:
    Session(RawSocket& raw_socket, const Options& opts)
        : socket(raw_socket), options(opts),
          connection(raw_socket, "0.0.0.0", opts.port, "0.0.0.0", 0) {}

    void run() {
        connection.listen();
        while (connection.get_state() != TcpState::CLOSED) {
            receive_packet();
            connection.check_timeouts();
            if (!is_open()) continue;

            if (phase == Phase::WAITING_FOR_CLIENT) {
                head_deadline = std::chrono::steady_clock::now() + REQUEST_TIMEOUT;
                phase = Phase::READING_REQUEST;
            }

            try {
                if (phase == Phase::READING_REQUEST) read_request();
                if (phase == Phase::SENDING_FILE) send_file();
            } catch (...) {
                close("Error while serving the client");
            }
        }
    }

private:
    enum class Phase { WAITING_FOR_CLIENT, READING_REQUEST, SENDING_FILE, CLOSING };

    RawSocket& socket;
    const Options& options;
    TcpConnection connection;
    Phase phase = Phase::WAITING_FOR_CLIENT;
    std::chrono::steady_clock::time_point head_deadline;
    std::string request_head;
    std::ifstream file;

    bool is_open() const {
        const TcpState state = connection.get_state();
        return state == TcpState::ESTABLISHED || state == TcpState::CLOSE_WAIT;
    }

    void receive_packet() {
        struct pollfd pfd = {socket.get_fd(), POLLIN, 0};
        if (poll(&pfd, 1, POLL_MS) <= 0 || !(pfd.revents & POLLIN)) return;

        uint8_t packet[65536];
        std::string source_ip;
        const ssize_t length = socket.receive_packet(packet, sizeof(packet), source_ip);
        if (length > 0) connection.parse_packet(packet, static_cast<size_t>(length));
    }

    void close(const std::string& reason) {
        std::cerr << reason << ". Closing connection.\n";
        phase = Phase::CLOSING;
        if (file.is_open()) file.close();
        connection.disconnect();
    }

    void send(const std::string& data) {
        connection.send_data(reinterpret_cast<const uint8_t*>(data.data()), data.size());
    }

    void read_request() {
        if (std::chrono::steady_clock::now() >= head_deadline) {
            return close("Timed out waiting for the request head");
        }

        const std::vector<uint8_t> data = connection.receive_data();
        request_head.append(data.begin(), data.end());
        if (request_head.size() > MAX_REQUEST_HEAD) return close("Request head too large");

        if (request_head.find("\r\n\r\n") == std::string::npos) {
            // no more data is coming
            if (connection.get_state() == TcpState::CLOSE_WAIT) {
                close("Client closed before sending a full request head");
            }
            return;
        }

        HttpResponse response =
            handle_request(request_head.substr(0, request_head.find("\r\n")), options.docroot);
        send(response.head + response.body);

        if (response.file.is_open()) {
            file = std::move(response.file);
            phase = Phase::SENDING_FILE;
        } else {
            close("Served HTTP " + std::to_string(response.status));
        }
    }

    // keep the queue topped up instead of loading the whole file
    void send_file() {
        uint8_t chunk[FILE_CHUNK_BYTES];
        while (connection.queued_bytes() < MAX_QUEUED_BYTES) {
            const size_t wanted = std::min(sizeof(chunk), MAX_QUEUED_BYTES - connection.queued_bytes());
            file.read(reinterpret_cast<char*>(chunk), static_cast<std::streamsize>(wanted));
            if (file.gcount() > 0) connection.send_data(chunk, static_cast<size_t>(file.gcount()));

            if (file.eof()) return close("Served HTTP 200");
            if (file.fail()) return close("Failed while reading the response file");
        }
    }
};
}

int main(int argc, char* argv[]) {
    Options options;
    if (!parse_options(argc, argv, options)) {
        std::cerr << "Invalid port argument.\n";
        return 2;
    }
    if (!options.log_file.empty()) packet_logger.open(options.log_file);

    std::cerr << "Starting server on port " << options.port
              << " serving directory '" << options.docroot << "'\n";

    RawSocket raw_socket;
    if (!raw_socket.open_socket()) return 2;

    while (true) {
        std::cerr << "Listening for incoming connections...\n";
        Session(raw_socket, options).run();
        std::cerr << "Connection closed.\n";
    }
}
