#include <iostream>
#include <string>
#include <vector>
#include <fstream>
#include <regex>
#include <poll.h>
#include <unistd.h>
#include <random>
#include <chrono>
#include <netdb.h>       
#include <sys/socket.h>  
#include <arpa/inet.h>   // FIX 9: Explicitly included

#include "raw_socket.h"
#include "tcp_connection.h"
#include "logger.h"

struct ParsedUrl {
    std::string raw_host; 
    std::string ip;
    uint16_t port;
    std::string path;
};

std::string resolve_hostname(const std::string& hostname) {
    struct addrinfo hints = {}, *res;
    hints.ai_family = AF_INET; 
    if (getaddrinfo(hostname.c_str(), nullptr, &hints, &res) != 0) {
        exit(2); // DNS failure requires exit 2
    }
    struct sockaddr_in* addr = (struct sockaddr_in*)res->ai_addr;
    char ip_str[INET_ADDRSTRLEN];
    inet_ntop(AF_INET, &addr->sin_addr, ip_str, INET_ADDRSTRLEN);
    freeaddrinfo(res);
    return std::string(ip_str);
}

std::string get_local_ip_for_target(const std::string& target_ip, uint16_t target_port) {
    int sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (sock < 0) return "0.0.0.0";
    struct sockaddr_in serv = {};
    serv.sin_family = AF_INET;
    serv.sin_port = htons(target_port);
    inet_pton(AF_INET, target_ip.c_str(), &serv.sin_addr);
    connect(sock, (const struct sockaddr*)&serv, sizeof(serv));
    
    struct sockaddr_in name;
    socklen_t namelen = sizeof(name);
    getsockname(sock, (struct sockaddr*)&name, &namelen);
    char buffer[INET_ADDRSTRLEN];
    inet_ntop(AF_INET, &name.sin_addr, buffer, INET_ADDRSTRLEN);
    close(sock);
    return std::string(buffer);
}

int main(int argc, char* argv[]) {
    std::string url = "";
    std::string log_file = "";
    std::string out_file = "";

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--log" && i + 1 < argc) log_file = argv[++i];
        else if (arg == "-o" && i + 1 < argc) out_file = argv[++i];
        else if (url.empty()) url = arg;
    }

    if (url.empty()) return 2;
    if (!log_file.empty()) packet_logger.open(log_file);

    ParsedUrl target = {"", "", 80, "/"};
    // FIX 5: Robust Regex (Case insensitive HTTP, handles missing slashes for query params)
    std::regex url_regex(R"(^https?://([^:/]+)(?::(\d+))?(.*)$)", std::regex_constants::icase);
    std::smatch match;

    if (std::regex_match(url, match, url_regex)) {
        std::string hostname = match[1].str();
        target.raw_host = hostname;
        target.ip = resolve_hostname(hostname);

        if (match[2].matched) {
            try { 
                int p = std::stoi(match[2].str()); 
                // FIX 3: Strict port bounds checking
                if (p <= 0 || p > 65535) return 2;
                target.port = p;
            } catch (...) { return 2; }
            target.raw_host += ":" + match[2].str(); 
        }
        
        std::string path_str = match[3].str();
        if (path_str.empty() || path_str[0] != '/') {
            target.path = "/" + path_str;
        } else {
            target.path = path_str;
        }
    } else {
        return 2;
    }

    std::string client_ip = get_local_ip_for_target(target.ip, target.port);
    
    std::random_device rd;
    std::mt19937 gen(rd());
    std::uniform_int_distribution<uint16_t> port_dist(61000, 65535);
    uint16_t client_port = port_dist(gen);

    RawSocket raw_socket; 
    if (!raw_socket.open_socket()) return 2;

    TcpConnection connection(raw_socket, client_ip, client_port, target.ip, target.port);
    connection.connect();

    bool http_request_sent = false;
    bool http_headers_parsed = false;
    bool http_transfer_complete = false;
    
    int http_status_code = 0;
    size_t content_length = 0;
    bool is_chunked = false;
    bool has_content_length = false; 
    
    std::vector<uint8_t> http_buffer;
    std::ofstream output_file;

    struct pollfd pfd;
    pfd.fd = raw_socket.get_fd();
    pfd.events = POLLIN;
    uint8_t recv_buffer[65536];

    auto last_receive_time = std::chrono::steady_clock::now();
    const std::vector<uint8_t> crlf = {'\r', '\n'};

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

        bool is_connected = (connection.get_state() == TcpState::ESTABLISHED || 
                             connection.get_state() == TcpState::CLOSE_WAIT || 
                             connection.get_state() == TcpState::FIN_WAIT_1 || 
                             connection.get_state() == TcpState::FIN_WAIT_2 || 
                             connection.get_state() == TcpState::LAST_ACK);

        if (is_connected && !http_transfer_complete) {

            auto now = std::chrono::steady_clock::now();
            if (std::chrono::duration_cast<std::chrono::seconds>(now - last_receive_time).count() >= 10) {
                return 2; 
            }
            
            if (!http_request_sent) {
                std::string request = "GET " + target.path + " HTTP/1.1\r\n"
                                      "Host: " + target.raw_host + "\r\n"
                                      "Connection: close\r\n\r\n"; 
                
                connection.send_data(reinterpret_cast<const uint8_t*>(request.data()), request.size());
                http_request_sent = true;
                // FIX 1: Reset the 10-second timer to not penalize the HTTP read for handshake delays
                last_receive_time = std::chrono::steady_clock::now();
            }
            
            std::vector<uint8_t> new_data = connection.receive_data();
            if (!new_data.empty()) {
                http_buffer.insert(http_buffer.end(), new_data.begin(), new_data.end());
                last_receive_time = std::chrono::steady_clock::now(); 
            }

            // FIX 4: If the server closed early before sending all data, exit immediately
            if (!http_transfer_complete && (connection.get_state() == TcpState::CLOSE_WAIT)) {
                if (has_content_length && content_length > 0) return 2;
                if (is_chunked) return 2;
            }

            if (!http_headers_parsed && !http_buffer.empty()) {
                std::string current_str(http_buffer.begin(), http_buffer.end());
                size_t header_end = current_str.find("\r\n\r\n");

                if (header_end != std::string::npos) {
                    std::string headers = current_str.substr(0, header_end);
                    
                    std::string status_line = headers.substr(0, headers.find("\r\n"));
                    std::cerr << status_line << "\n"; // The only required stderr output
                    
                    std::smatch status_match;
                    if (std::regex_search(headers, status_match, std::regex(R"(HTTP/1\.[01]\s+(\d{3}))"))) {
                        try { http_status_code = std::stoi(status_match[1].str()); } 
                        catch (...) { return 2; }
                    }

                    if (std::regex_search(headers, std::regex(R"((?:^|\r\n)Transfer-Encoding:\s*chunked)", std::regex_constants::icase))) {
                        is_chunked = true;
                    }
                    else {
                        std::smatch cl_match;
                        if (std::regex_search(headers, cl_match, std::regex(R"((?:^|\r\n)Content-Length:\s*(\d+))", std::regex_constants::icase))) {
                            try { 
                                content_length = std::stoull(cl_match[1].str()); 
                                has_content_length = true;
                            } 
                            catch (...) { return 2; }
                        } 
                    }

                    // FIX 6: Malformed status line check
                    if (http_status_code == 0) return 2;

                    if (!out_file.empty()) {
                        output_file.open(out_file, std::ios::binary);
                        // FIX 4: Exit 2 immediately if the output file fails to open
                        if (!output_file.is_open()) return 2;
                    }
                    
                    http_headers_parsed = true;
                    http_buffer.erase(http_buffer.begin(), http_buffer.begin() + header_end + 4);

                    if (http_status_code == 204 || http_status_code == 304) {
                        http_transfer_complete = true;
                    }
                }
            }

            if (http_headers_parsed && !http_transfer_complete) {
                if (is_chunked) {
                    while (true) {
                        // FIX 7: O(N) chunk parsing using vector iterators instead of full string copies
                        auto crlf_it = std::search(http_buffer.begin(), http_buffer.end(), crlf.begin(), crlf.end());
                        if (crlf_it == http_buffer.end()) break; 

                        std::string hex_str(http_buffer.begin(), crlf_it);
                        size_t crlf_pos = std::distance(http_buffer.begin(), crlf_it);

                        size_t chunk_size;
                        try { 
                            chunk_size = std::stoull(hex_str, nullptr, 16); 
                        } catch (...) { return 2; }

                        if (chunk_size == 0) {
                            http_transfer_complete = true;
                            break; 
                        }

                        if (http_buffer.size() >= crlf_pos + 2 + chunk_size + 2) {
                            if (!out_file.empty()) {
                                output_file.write(reinterpret_cast<const char*>(http_buffer.data() + crlf_pos + 2), chunk_size);
                            } else {
                                std::cout.write(reinterpret_cast<const char*>(http_buffer.data() + crlf_pos + 2), chunk_size);
                            }
                            http_buffer.erase(http_buffer.begin(), http_buffer.begin() + crlf_pos + 2 + chunk_size + 2);
                        } else {
                            break; 
                        }
                    }
                }
                else if (has_content_length) {
                    if (!http_buffer.empty()) {
                        size_t bytes_to_write = std::min((size_t)content_length, http_buffer.size());
                        if (!out_file.empty()) {
                            output_file.write(reinterpret_cast<const char*>(http_buffer.data()), bytes_to_write);
                        } else {
                            std::cout.write(reinterpret_cast<const char*>(http_buffer.data()), bytes_to_write);
                        }
                        content_length -= bytes_to_write;
                        http_buffer.erase(http_buffer.begin(), http_buffer.begin() + bytes_to_write);
                    }
                    if (content_length == 0) {
                        http_transfer_complete = true;
                    }
                } 
                else {
                    if (!http_buffer.empty()) {
                        if (!out_file.empty()) {
                            output_file.write(reinterpret_cast<const char*>(http_buffer.data()), http_buffer.size());
                        } else {
                            std::cout.write(reinterpret_cast<const char*>(http_buffer.data()), http_buffer.size());
                        }
                        http_buffer.clear();
                    }
                    if (connection.get_state() == TcpState::LAST_ACK || connection.get_state() == TcpState::CLOSE_WAIT) {
                        http_transfer_complete = true;
                    }
                }
            }
            
            if (http_transfer_complete) {
                if (output_file.is_open()) output_file.close();
                if (connection.get_state() == TcpState::ESTABLISHED || connection.get_state() == TcpState::CLOSE_WAIT) {
                    connection.disconnect(); 
                }
            }
        }
    }

    if (!http_transfer_complete) {
        return 2; 
    } else if (http_status_code >= 200 && http_status_code < 300) {
        return 0; 
    } else {
        return 1; 
    }
}