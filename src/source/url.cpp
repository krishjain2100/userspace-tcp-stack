#include <algorithm>
#include <cctype>

#include "../include/url.h"

bool parse_url(const std::string& text, Url& url) {
    const std::string scheme = "http://";
    if (text.size() < scheme.size()) return false;
    for (size_t i = 0; i < scheme.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(text[i])) != scheme[i]) return false;
    }

    const size_t path_start = std::min(text.find_first_of("/?", scheme.size()), text.size());
    const std::string authority = text.substr(scheme.size(), path_start - scheme.size());
    const std::string path = text.substr(path_start);

    const size_t colon = authority.find(':');
    url.host = authority.substr(0, colon);
    if (url.host.empty()) return false;

    url.port = 80;
    if (colon != std::string::npos) {
        const std::string port_text = authority.substr(colon + 1);
        if (port_text.empty() || !std::all_of(port_text.begin(), port_text.end(),
                                              [](unsigned char c) { return std::isdigit(c); })) {
            return false;
        }
        try {
            const unsigned long port = std::stoul(port_text);
            if (port == 0 || port > 65535) return false;
            url.port = static_cast<uint16_t>(port);
        } catch (...) {
            return false;
        }
    }

    url.host_header = authority;
    url.path = (path.empty() || path[0] != '/') ? "/" + path : path;
    return true;
}
