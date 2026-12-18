#include <algorithm>
#include <cctype>
#include <regex>

#include "../include/http_response_parser.h"

namespace {
constexpr size_t MAX_HEADER_BYTES = 16384;
const std::string CRLF = "\r\n";
const std::string HEADER_END = "\r\n\r\n";
}

void ResponseParser::fail(const std::string& message) {
    state = State::FAILED;
    error_message = message;
}

std::vector<uint8_t> ResponseParser::take_body() {
    std::vector<uint8_t> result;
    result.swap(body);
    return result;
}

void ResponseParser::feed(const std::vector<uint8_t>& data) {
    if (complete() || failed()) return;
    buffer.insert(buffer.end(), data.begin(), data.end());

    // skip 1xx responses
    while (state == State::HEADERS && parse_headers()) {}

    if (state == State::LENGTH_BODY) parse_length_body();
    else if (state == State::CHUNKED_BODY) parse_chunks();
    else if (state == State::UNTIL_CLOSE_BODY) move_to_body(0, buffer.size());
}

void ResponseParser::connection_closed() {
    if (state == State::HEADERS) fail("connection closed before the response headers");
    else if (state == State::UNTIL_CLOSE_BODY) state = State::COMPLETE;
    else if (state == State::LENGTH_BODY || state == State::CHUNKED_BODY) fail("incomplete body");
}

bool ResponseParser::parse_headers() {
    const auto end = std::search(buffer.begin(), buffer.end(), HEADER_END.begin(), HEADER_END.end());
    const size_t header_size = end - buffer.begin();
    if (header_size > MAX_HEADER_BYTES) {
        fail("response headers too large");
        return false;
    }
    if (end == buffer.end()) return false;

    const std::string headers(buffer.begin(), end);
    const std::string first_line = headers.substr(0, headers.find(CRLF));
    buffer.erase(buffer.begin(), end + HEADER_END.size());

    static const std::regex status_regex(R"(^HTTP/1\.[01]\s+(\d{3}))");
    static const std::regex chunked_regex(
        R"((?:^|\r\n)Transfer-Encoding:[^\r\n]*chunked)", std::regex_constants::icase);
    static const std::regex length_regex(
        R"((?:^|\r\n)Content-Length:\s*(\d+))", std::regex_constants::icase);

    std::smatch match;
    if (!std::regex_search(first_line, match, status_regex)) {
        fail("malformed status line");
        return false;
    }
    code = std::stoi(match[1].str());
    if (code >= 100 && code < 200) return true;
    status = first_line;

    if (code == 204 || code == 304) {
        state = State::COMPLETE; // no body
    } else if (std::regex_search(headers, chunked_regex)) {
        state = State::CHUNKED_BODY;
    } else if (std::regex_search(headers, match, length_regex)) {
        try {
            length_left = std::stoull(match[1].str());
            state = State::LENGTH_BODY;
        } catch (...) {
            fail("invalid Content-Length");
        }
    } else {
        state = State::UNTIL_CLOSE_BODY;
    }
    return true;
}

void ResponseParser::move_to_body(size_t offset, size_t length) {
    const auto start = buffer.begin() + offset;
    body.insert(body.end(), start, start + length);
    buffer.erase(buffer.begin(), start + length);
}

void ResponseParser::parse_length_body() {
    const size_t length = std::min(length_left, buffer.size());
    move_to_body(0, length);
    length_left -= length;
    if (length_left == 0) state = State::COMPLETE;
}

void ResponseParser::parse_chunks() {
    while (true) {
        const auto line_end = std::search(buffer.begin(), buffer.end(), CRLF.begin(), CRLF.end());
        if (line_end == buffer.end()) return;

        // stoull stops at ";", so extensions are ignored
        const std::string size_line(buffer.begin(), line_end);
        size_t chunk_size = 0;
        try {
            if (size_line.empty() || !std::isxdigit(static_cast<unsigned char>(size_line[0]))) {
                return fail("invalid chunk size");
            }
            chunk_size = std::stoull(size_line, nullptr, 16);
        } catch (...) {
            return fail("invalid chunk size");
        }

        if (chunk_size == 0) {
            state = State::COMPLETE;
            return;
        }

        // chunk not complete yet
        const size_t data_start = size_line.size() + CRLF.size();
        const size_t available = buffer.size() - data_start;
        if (available < CRLF.size() || chunk_size > available - CRLF.size()) return;

        move_to_body(data_start, chunk_size);
        buffer.erase(buffer.begin(), buffer.begin() + CRLF.size());
    }
}
