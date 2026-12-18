#include <iostream>
#include <unistd.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <fcntl.h>
#include <cstring>
#include <cerrno>

#include "../include/raw_socket.h"

RawSocket::RawSocket() : sock_fd(-1) {}

RawSocket::~RawSocket() {
    if (sock_fd >= 0) {
        close(sock_fd);
    }
}

bool RawSocket::open_socket() {
    sock_fd = socket(AF_INET, SOCK_RAW, IPPROTO_TCP);
    if (sock_fd < 0) {
        std::cerr << "Failed to create raw socket. Are you running with sudo? Error: " << strerror(errno) << "\n";
        return false;
    }

    const int socket_buffer_size = 4 * 1024 * 1024;
    if (setsockopt(sock_fd, SOL_SOCKET, SO_SNDBUF, &socket_buffer_size,
                   sizeof(socket_buffer_size)) < 0) {
        std::cerr << "Failed to increase raw socket send buffer: "
                  << strerror(errno) << "\n";
    }
    if (setsockopt(sock_fd, SOL_SOCKET, SO_RCVBUF, &socket_buffer_size,
                   sizeof(socket_buffer_size)) < 0) {
        std::cerr << "Failed to increase raw socket receive buffer: "
                  << strerror(errno) << "\n";
    }

    // we build the IP header ourselves
    int opt = 1;
    if (setsockopt(sock_fd, IPPROTO_IP, IP_HDRINCL, &opt, sizeof(opt)) < 0) {
        std::cerr << "Failed to set IP_HDRINCL. Error: " << strerror(errno) << "\n";
        close(sock_fd);
        sock_fd = -1;
        return false;
    }

    int flags = fcntl(sock_fd, F_GETFL, 0);
    fcntl(sock_fd, F_SETFL, flags | O_NONBLOCK);

    return true;
}

ssize_t RawSocket::send_packet(const void* buffer, size_t length, const std::string& dest_ip) {
    struct sockaddr_in dest_addr;
    std::memset(&dest_addr, 0, sizeof(dest_addr));
    dest_addr.sin_family = AF_INET;

    if (inet_pton(AF_INET, dest_ip.c_str(), &dest_addr.sin_addr) <= 0) {
        std::cerr << "Invalid destination IP format: " << dest_ip << "\n";
        return -1;
    }

    ssize_t bytes_sent = sendto(sock_fd, buffer, length, 0,
                                (struct sockaddr*)&dest_addr, sizeof(dest_addr));

    if (bytes_sent < 0) {
        std::cerr << "Packet send failed; TCP will recover by retransmitting. Error: "
                  << strerror(errno) << "\n";
    } else if (static_cast<size_t>(bytes_sent) != length) {
        std::cerr << "Packet send was incomplete (" << bytes_sent << " of "
                  << length << " bytes).\n";
    }
    return bytes_sent;
}

ssize_t RawSocket::receive_packet(void* buffer, size_t max_length, std::string& src_ip) {
    struct sockaddr_in src_addr;
    socklen_t addr_len = sizeof(src_addr);

    ssize_t bytes_read = recvfrom(sock_fd, buffer, max_length, 0,
                                  (struct sockaddr*)&src_addr, &addr_len);

    if (bytes_read > 0) {
        char ip_str[INET_ADDRSTRLEN];
        if (inet_ntop(AF_INET, &(src_addr.sin_addr), ip_str, INET_ADDRSTRLEN) != nullptr) {
            src_ip = std::string(ip_str);
        } else {
            src_ip = "";
        }
    }

    return bytes_read;
}
