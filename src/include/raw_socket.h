#pragma once
#include <string>
#include <cstdint>
#include <cstddef>
#include <sys/types.h>

class RawSocket {
private:
    int sock_fd;

public:
    RawSocket();
    ~RawSocket();

    bool open_socket();

    int get_fd() const { return sock_fd; }

    ssize_t send_packet(const void* buffer, size_t length, const std::string& dest_ip);

    ssize_t receive_packet(void* buffer, size_t max_length, std::string& src_ip);
};
