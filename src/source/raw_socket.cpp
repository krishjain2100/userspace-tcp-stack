#include <iostream>
#include <unistd.h>      // For close()
#include <sys/socket.h>  // Core socket APIs (socket, sendto, recvfrom)
#include <netinet/in.h>  // IPv4 structures (sockaddr_in)
#include <arpa/inet.h>   // IP string conversions (inet_pton, inet_ntop)
#include <fcntl.h>       // File control for non-blocking flags
#include <cstring>       // For std::memset and strerror
#include <cerrno>        // For errno

#include "../include/raw_socket.h"

RawSocket::RawSocket() : sock_fd(-1) {}

RawSocket::~RawSocket() {
    // Edge Case: Prevent resource leaks by ensuring the socket closes if the object is destroyed.
    if (sock_fd >= 0) {
        close(sock_fd);
    }
}

bool RawSocket::open_socket() {
    /*
     * AF_INET: Use IPv4.
     * SOCK_RAW: Bypass the kernel's transport layer (TCP/UDP)[cite: 21].
     * IPPROTO_TCP: Tell the kernel we are injecting/reading packets destined for TCP.
     */
    sock_fd = socket(AF_INET, SOCK_RAW, IPPROTO_TCP);
    if (sock_fd < 0) {
        // Edge Case: Raw sockets require root privileges. This prints the exact OS error if run without sudo.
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

    /*
     * CRITICAL REQUIREMENT: IP_HDRINCL
     * This socket option explicitly tells the Linux kernel: "Do NOT prepend your own IPv4 header.
     * I have already built the complete IPv4 header myself." Failing to set this breaks T1.
     */
    int opt = 1;
    if (setsockopt(sock_fd, IPPROTO_IP, IP_HDRINCL, &opt, sizeof(opt)) < 0) {
        std::cerr << "Failed to set IP_HDRINCL. Error: " << strerror(errno) << "\n";
        close(sock_fd);
        return false;
    }

    /*
     * EDGE CASE PRECAUTION: Non-blocking I/O.
     * Because we will use poll() in our main event loop later, we cannot allow recvfrom()
     * to "block" (freeze the program) if a packet gets lost. We set O_NONBLOCK so the OS
     * instantly returns control to our application if there is nothing to read.
     */
    int flags = fcntl(sock_fd, F_GETFL, 0);
    fcntl(sock_fd, F_SETFL, flags | O_NONBLOCK);

    return true;
}

ssize_t RawSocket::send_packet(const void* buffer, size_t length, const std::string& dest_ip) {
    // sockaddr_in is required by sendto() so the kernel knows the physical routing destination,
    // even though our custom IPv4 header already contains this IP internally.
    struct sockaddr_in dest_addr;
    std::memset(&dest_addr, 0, sizeof(dest_addr));
    dest_addr.sin_family = AF_INET;

    // inet_pton (Presentation to Network) safely converts a human-readable string ("10.10.3.10")
    // into a 32-bit Big-Endian integer for the network card.
    if (inet_pton(AF_INET, dest_ip.c_str(), &dest_addr.sin_addr) <= 0) {
        std::cerr << "Invalid destination IP format: " << dest_ip << "\n";
        return -1;
    }

    // sendto() injects our fully formed buffer (IPv4 + TCP + Data) directly onto the wire.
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

    // recvfrom() grabs the raw bytes directly off the network interface.
    ssize_t bytes_read = recvfrom(sock_fd, buffer, max_length, 0,
                                  (struct sockaddr*)&src_addr, &addr_len);

    if (bytes_read > 0) {
        // inet_ntop (Network to Presentation) extracts the sender's IP from the kernel's
        // sockaddr_in struct and converts it back into a readable C++ string for filtering.
        char ip_str[INET_ADDRSTRLEN];
        // Check if inet_ntop successfully returned the pointer
        if (inet_ntop(AF_INET, &(src_addr.sin_addr), ip_str, INET_ADDRSTRLEN) != nullptr) {
            src_ip = std::string(ip_str);
        } else {
            src_ip = ""; // Empty string signals a parsing failure to the caller
        }
    }

    // Because the socket is non-blocking, returning -1 with errno == EAGAIN is normal.
    // It just means the kernel's buffer is currently empty.
    return bytes_read;
}