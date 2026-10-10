#ifndef LOGGER_H
#define LOGGER_H

#include <string>
#include <fstream>
#include <cstdint>
#include "protocols.h"

class Logger {
private:
    std::ofstream log_file;
    bool active;

public:
    Logger();
    ~Logger();

    // Opens the log file when the user passes --log
    void open(const std::string& filename);

    // Formats and writes the packet strictly to Section 2.6 rules
    void log_packet(bool is_send, uint32_t src_ip, uint16_t src_port, 
                    uint32_t dst_ip, uint16_t dst_port,
                    const ipv4_header* ip_hdr, const tcp_header* tcp_hdr, 
                    size_t payload_len, int mss_opt);
};

// Global instance accessible anywhere in the program
extern Logger packet_logger;

#endif // LOGGER_H