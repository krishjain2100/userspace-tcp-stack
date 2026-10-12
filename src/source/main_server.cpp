#include <iostream>
#include <string>
#include <vector>
#include <fstream>
#include <sstream>
#include <poll.h>
#include <unistd.h>
#include <sys/stat.h>
#include <chrono>
#include <algorithm>
#include <cctype>

#include "../include/raw_socket.h"
#include "../include/tcp_connection.h"
#include "../include/logger.h"

std::string get_content_type(const std::string& path) {
    size_t slash_pos = path.find_last_of('/');
    size_t dot_pos = path.find_last_of('.');

    if (dot_pos == std::string::npos || (slash_pos != std::string::npos && dot_pos < slash_pos)) {
        return "application/octet-stream";
    }

    std::string ext = path.substr(dot_pos);
    std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);

    if (ext == ".html" || ext == ".htm") return "text/html";
    if (ext == ".txt") return "text/plain";
    if (ext == ".css") return "text/css";
    if (ext == ".js") return "application/javascript";
    if (ext == ".json") return "application/json";
    if (ext == ".png") return "image/png";
    if (ext == ".jpg" || ext == ".jpeg") return "image/jpeg";
    if (ext == ".gif") return "image/gif";
    if (ext == ".pdf") return "application/pdf";
    return "application/octet-stream";
}

int main(int argc, char* argv[]) {
    uint16_t port = 8080;
    std::string docroot = "./www";
    std::string log_file = "";

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "-p" && i + 1 < argc) {
            try {
                int p = std::stoi(argv[++i]);
                if (p <= 0 || p > 65535) return 2;
                port = static_cast<uint16_t>(p);
            } catch (...) {
                std::cerr << "Invalid port argument.\n"; return 2;
            }
        }
        else if (arg == "-d" && i + 1 < argc) docroot = argv[++i];
        else if (arg == "--log" && i + 1 < argc) log_file = argv[++i];
    }

    if (!log_file.empty()) {
        packet_logger.open(log_file);
    }

    std::cerr << "Starting Server on port " << port << " serving directory '" << docroot << "'\n";

    RawSocket raw_socket;
    if (!raw_socket.open_socket()) {
        std::cerr << "Failed to open raw socket. Exiting.\n";
        return 2;
    }

    struct pollfd pfd;
    pfd.fd = raw_socket.get_fd();
    pfd.events = POLLIN;
    uint8_t recv_buffer[65536];

    while (true) {
        TcpConnection connection(raw_socket, "0.0.0.0", port, "0.0.0.0", 0);
        connection.listen();

        std::vector<uint8_t> http_buffer;
        bool http_response_sent = false;
        bool file_response_streaming = false;
        bool file_response_finished = false;
        std::ifstream response_file;
        auto connection_start = std::chrono::steady_clock::now();
        bool handshake_finished = false;

        std::cerr << "Listening for incoming connections...\n";

        while (connection.get_state() != TcpState::CLOSED) {

            int poll_res = poll(&pfd, 1, 10);

            if (poll_res > 0 && (pfd.revents & POLLIN)) {
                std::string incoming_ip;
                int bytes_read = raw_socket.receive_packet(recv_buffer, sizeof(recv_buffer), incoming_ip);
                if (bytes_read > 0) {
                    connection.parse_packet(recv_buffer, bytes_read);
                }
            }

            connection.check_timeouts();
            if (connection.get_state() == TcpState::ESTABLISHED && !handshake_finished) {
                connection_start = std::chrono::steady_clock::now();
                handshake_finished = true;
            }

            bool is_connected = (connection.get_state() == TcpState::ESTABLISHED ||
                                 connection.get_state() == TcpState::CLOSE_WAIT ||
                                 connection.get_state() == TcpState::FIN_WAIT_1 ||
                                 connection.get_state() == TcpState::FIN_WAIT_2 ||
                                 connection.get_state() == TcpState::LAST_ACK);

            if (is_connected && !http_response_sent) {
                auto now = std::chrono::steady_clock::now();
                if (std::chrono::duration_cast<std::chrono::seconds>(now - connection_start).count() >= 10) {
                    std::cerr << "10s HTTP head timeout. Closing connection.\n";
                    http_response_sent = true;
                    connection.disconnect();
                    continue;
                }

                std::vector<uint8_t> new_data = connection.receive_data();
                if (!new_data.empty()) {
                    http_buffer.insert(http_buffer.end(), new_data.begin(), new_data.end());
                }

                // Limit buffered request heads to 16 KiB.
                if (http_buffer.size() > 16384) {
                    std::cerr << "Request head too large. Dropping.\n";
                    http_response_sent = true;
                    connection.disconnect();
                    continue;
                }

                // Drop the connection if request processing or response allocation fails.
                try {
                    std::string current_str(http_buffer.begin(), http_buffer.end());
                    size_t header_end = current_str.find("\r\n\r\n");

                    if (header_end != std::string::npos) {
                        std::string request_line = current_str.substr(0, current_str.find("\r\n"));
                        std::string method, target, version;

                        std::string response_headers;
                        std::vector<uint8_t> response_body;
                        size_t content_len_val = 0;
                        int status_code = 200;
                        std::string status_msg = "OK";
                        std::string final_filepath = "";

                        size_t space1 = request_line.find(' ');
                        size_t space2 = (space1 != std::string::npos) ? request_line.find(' ', space1 + 1) : std::string::npos;
                        size_t space3 = (space2 != std::string::npos) ? request_line.find(' ', space2 + 1) : std::string::npos;

                        if (space1 == std::string::npos || space2 == std::string::npos || space3 != std::string::npos) {
                            status_code = 400; status_msg = "Bad Request";
                        } else {
                            method = request_line.substr(0, space1);
                            target = request_line.substr(space1 + 1, space2 - space1 - 1);
                            version = request_line.substr(space2 + 1);
                            final_filepath = target;

                            if (method.empty() || target.empty() || target[0] != '/' ||
                                version.length() != 8 || version.substr(0, 5) != "HTTP/" ||
                                !isdigit(version[5]) || version[6] != '.' || !isdigit(version[7])) {
                                status_code = 400; status_msg = "Bad Request";
                            }
                            else if (method != "GET" && method != "HEAD") {
                                status_code = 501; status_msg = "Not Implemented";
                            }
                            else {
                                size_t query_pos = target.find('?');
                                if (query_pos != std::string::npos) {
                                    target = target.substr(0, query_pos);
                                }

                                if (target == ".." || target.find("/../") != std::string::npos ||
                                    target.find("../") == 0 ||
                                    (target.length() >= 3 && target.substr(target.length() - 3) == "/..")) {
                                    status_code = 403; status_msg = "Forbidden";
                                }
                                else {
                                    std::string filepath = docroot + target;
                                    struct stat path_stat;

                                    if (stat(filepath.c_str(), &path_stat) != 0) {
                                        status_code = 404; status_msg = "Not Found";
                                    } else {
                                        if (S_ISDIR(path_stat.st_mode) || filepath.back() == '/') {
                                            if (filepath.back() != '/') filepath += "/";
                                            filepath += "index.html";
                                            if (stat(filepath.c_str(), &path_stat) != 0) {
                                                status_code = 404; status_msg = "Not Found";
                                            }
                                        }

                                        final_filepath = filepath;

                                        if (status_code == 200) {
                                            if (!S_ISREG(path_stat.st_mode)) {
                                                status_code = 404; status_msg = "Not Found";
                                            } else {
                                                if (method == "GET") {
                                                    response_file.open(filepath, std::ios::binary);
                                                    if (!response_file.is_open()) {
                                                        status_code = 404; status_msg = "Not Found";
                                                    }
                                                }
                                                content_len_val = path_stat.st_size;
                                            }
                                        }
                                    }
                                }
                            }
                        }

                        if (status_code != 200) {
                            std::string error_html = "<html><body><h1>" + std::to_string(status_code) + " " + status_msg + "</h1></body></html>";
                            if (method != "HEAD") {
                                response_body = std::vector<uint8_t>(error_html.begin(), error_html.end());
                            }
                            content_len_val = error_html.length();
                        }

                        response_headers = "HTTP/1.1 " + std::to_string(status_code) + " " + status_msg + "\r\n"
                                           "Content-Length: " + std::to_string(content_len_val) + "\r\n"
                                           "Content-Type: " + (status_code == 200 ? get_content_type(final_filepath) : "text/html") + "\r\n"
                                           "Connection: close\r\n\r\n";

                        std::vector<uint8_t> full_response(response_headers.begin(), response_headers.end());

                        if (method != "HEAD") {
                            full_response.insert(full_response.end(), response_body.begin(), response_body.end());
                        }

                        connection.send_data(full_response.data(), full_response.size());
                        http_response_sent = true;

                        std::cerr << "Served HTTP " << status_code << ". Initiating teardown.\n";
                        file_response_streaming =
                            status_code == 200 && method == "GET";
                        if (!file_response_streaming) {
                            if (response_file.is_open()) response_file.close();
                            connection.disconnect();
                        }
                    }
                } catch (...) {
                    std::cerr << "Server caught memory allocation/processing exception. Dropping client.\n";
                    http_response_sent = true;
                    if (response_file.is_open()) response_file.close();
                    connection.disconnect();
                }
            }

            if (file_response_streaming && is_connected) {
                constexpr size_t max_queued_bytes = 256 * 1024;
                uint8_t body_chunk[16384];
                while (connection.queued_bytes() < max_queued_bytes &&
                       !file_response_finished) {
                    const size_t read_size = std::min(
                        sizeof(body_chunk),
                        max_queued_bytes - connection.queued_bytes());
                    response_file.read(reinterpret_cast<char*>(body_chunk),
                                       static_cast<std::streamsize>(read_size));
                    const std::streamsize bytes_read = response_file.gcount();
                    if (response_file.bad() ||
                        (response_file.fail() && !response_file.eof())) {
                        std::cerr << "Failed while reading response file. Dropping client.\n";
                        file_response_streaming = false;
                        response_file.close();
                        connection.disconnect();
                        break;
                    }

                    if (bytes_read > 0) {
                        connection.send_data(body_chunk,
                            static_cast<size_t>(bytes_read));
                    }
                    if (response_file.eof()) {
                        file_response_finished = true;
                        file_response_streaming = false;
                        response_file.close();
                        connection.disconnect();
                    }
                }
            }
        }
        std::cerr << "Connection closed. Resetting for next client...\n";
    }
    return 0;
}