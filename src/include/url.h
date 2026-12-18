#pragma once
#include <cstdint>
#include <string>

struct Url {
    std::string host;
    std::string host_header; // as written in the URL
    uint16_t port = 80;
    std::string path = "/";  // with query string
};

bool parse_url(const std::string& text, Url& url);
