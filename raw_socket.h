#ifndef RAW_SOCKET_H
#define RAW_SOCKET_H

#include <string>
#include <cstdint>
#include <cstddef>
#include <sys/types.h>

class RawSocket {
private:
    int sock_fd; // The raw file descriptor provided by the Linux kernel

public:
    RawSocket();
    ~RawSocket();

    // Opens the AF_INET SOCK_RAW socket and explicitly applies IP_HDRINCL
    bool open_socket();

    int get_fd() const { return sock_fd; }

    // Sends a fully constructed buffer (IPv4 + TCP + Payload) to a specific IP
    ssize_t send_packet(const void* buffer, size_t length, const std::string& dest_ip);

    // Receives raw bytes from the network and populates the source IP string
    ssize_t receive_packet(void* buffer, size_t max_length, std::string& src_ip);
};

#endif // RAW_SOCKET_H