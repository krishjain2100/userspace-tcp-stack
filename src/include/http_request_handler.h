#pragma once
#include <cstddef>
#include <fstream>
#include <string>

struct HttpRequest {
    std::string method;
    std::string target;
};

struct HttpResponse {
    int status = 200;
    std::string head;
    std::string body;   // errors only
    std::ifstream file; // open if the body is a file
};

// false if malformed
bool parse_request_line(const std::string& line, HttpRequest& request);

// returns 200, 403 or 404
int resolve_path(const std::string& docroot, const std::string& target,
                 std::string& filepath, size_t& file_size);

std::string get_content_type(const std::string& path);

HttpResponse handle_request(const std::string& request_line, const std::string& docroot);
