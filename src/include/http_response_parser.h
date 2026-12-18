#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// feed() bytes as they arrive, take_body() to get the decoded body
class ResponseParser {
public:
    void feed(const std::vector<uint8_t>& data);

    void connection_closed();

    bool headers_done() const { return state != State::HEADERS && !status.empty(); }
    bool complete() const { return state == State::COMPLETE; }
    bool failed() const { return state == State::FAILED; }

    int status_code() const { return code; }
    const std::string& status_line() const { return status; }
    const std::string& error() const { return error_message; }

    std::vector<uint8_t> take_body();

private:
    enum class State { HEADERS, LENGTH_BODY, CHUNKED_BODY, UNTIL_CLOSE_BODY, COMPLETE, FAILED };

    State state = State::HEADERS;
    std::vector<uint8_t> buffer; // not parsed yet
    std::vector<uint8_t> body;   // decoded, not taken yet
    size_t length_left = 0;
    int code = 0;
    std::string status;
    std::string error_message;

    void fail(const std::string& message);
    bool parse_headers(); // true if a header block was consumed
    void parse_length_body();
    void parse_chunks();
    void move_to_body(size_t offset, size_t length);
};
