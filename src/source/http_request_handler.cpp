#include <algorithm>
#include <cctype>
#include <sys/stat.h>

#include "../include/http_request_handler.h"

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

bool parse_request_line(const std::string& line, HttpRequest& request) {
    const size_t space1 = line.find(' ');
    if (space1 == std::string::npos) return false;
    const size_t space2 = line.find(' ', space1 + 1);
    if (space2 == std::string::npos) return false;
    if (line.find(' ', space2 + 1) != std::string::npos) return false;

    request.method = line.substr(0, space1);
    request.target = line.substr(space1 + 1, space2 - space1 - 1);
    const std::string version = line.substr(space2 + 1);

    const auto is_digit = [](unsigned char c) { return std::isdigit(c) != 0; };
    const bool version_ok = version.size() == 8 && version.compare(0, 5, "HTTP/") == 0 &&
                            is_digit(version[5]) && version[6] == '.' && is_digit(version[7]);
    return version_ok && !request.method.empty() && request.target[0] == '/';
}

static bool has_parent_segment(const std::string& path) {
    return (path + "/").find("/../") != std::string::npos;
}

int resolve_path(const std::string& docroot, const std::string& target,
                 std::string& filepath, size_t& file_size) {
    const std::string path = target.substr(0, target.find('?'));
    if (has_parent_segment(path)) return 403;

    filepath = docroot + path;
    struct stat info;
    if (stat(filepath.c_str(), &info) != 0) return 404;

    if (S_ISDIR(info.st_mode)) {
        if (filepath.back() != '/') filepath += "/";
        filepath += "index.html";
        if (stat(filepath.c_str(), &info) != 0) return 404;
    }
    if (!S_ISREG(info.st_mode)) return 404;

    file_size = static_cast<size_t>(info.st_size);
    return 200;
}

static const char* reason_phrase(int status) {
    switch (status) {
        case 200: return "OK";
        case 400: return "Bad Request";
        case 403: return "Forbidden";
        case 404: return "Not Found";
        default:  return "Not Implemented";
    }
}

HttpResponse handle_request(const std::string& request_line, const std::string& docroot) {
    HttpResponse response;
    HttpRequest request;
    std::string filepath;
    size_t content_length = 0;

    if (!parse_request_line(request_line, request)) {
        response.status = 400;
    } else if (request.method != "GET" && request.method != "HEAD") {
        response.status = 501;
    } else {
        response.status = resolve_path(docroot, request.target, filepath, content_length);
    }

    if (response.status == 200 && request.method == "GET") {
        response.file.open(filepath, std::ios::binary);
        if (!response.file.is_open()) response.status = 404;
    }

    const std::string status_text =
        std::to_string(response.status) + " " + reason_phrase(response.status);
    std::string content_type = "text/html";
    if (response.status == 200) {
        content_type = get_content_type(filepath);
    } else {
        const std::string html = "<html><body><h1>" + status_text + "</h1></body></html>";
        content_length = html.size();
        if (request.method != "HEAD") response.body = html;
    }

    response.head = "HTTP/1.1 " + status_text + "\r\n"
                    "Content-Length: " + std::to_string(content_length) + "\r\n"
                    "Content-Type: " + content_type + "\r\n"
                    "Connection: close\r\n\r\n";
    return response;
}
