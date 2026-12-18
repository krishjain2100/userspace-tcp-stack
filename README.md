# TCP and HTTP over raw sockets

A TCP implementation written from scratch in C++ on Linux raw sockets, with an HTTP/1.1
client and file server built on top of it. Every IPv4 and TCP header is built and parsed by hand.

By Krish Jain and Akash Tiwari. Started as a COL334 (Computer Networks) assignment at IIT Delhi;
the original problem statement is in `PS.pdf`.

## Features

* Three-way handshake, full teardown, RST handling, checksum verification
* Retransmission timeout, fast retransmit and NewReno congestion control
* Out-of-order buffering, peer window handling and zero-window probes
* Client: `Content-Length`, chunked and close-delimited responses
* Server: `GET` and `HEAD`, one connection at a time

Not implemented: window scaling, SACK, TIME_WAIT, IPv6, HTTPS, keep-alive, redirects. Without
window scaling, a connection is limited to 64 KB per round trip.

## Build

Needs Linux, `make` and g++ with C++17 (tested with gcc 11 on Ubuntu 22.04). No other libraries.

    make

## Run

Raw sockets need root. The client and server must be on different machines; loopback is not supported.

    sudo ./server/run-server [-p PORT] [-d DOCROOT] [--log LOGFILE]
    sudo ./client/run-client URL [-o OUTFILE] [--log LOGFILE]

The server defaults to port 8080 and `./www`. `--log` writes one line per TCP segment.

The launchers add an `iptables` rule that drops outgoing RST packets, because the kernel does not
know about these connections and would otherwise reset them. The rule stays until you remove it:

    sudo iptables -D OUTPUT -p tcp --tcp-flags RST RST -j DROP

Client exit codes: `0` complete 2xx response, `1` complete response with another status, `2` anything else.

## Test network

`netcfg/` configures four VMs (client, r1, r2, server) where requests and replies take different
paths. Each script takes that machine's interface names as arguments.

## Layout

| Path | Contents |
|---|---|
| `src/source/tcp_connection.cpp` | Connection states and outgoing packets |
| `src/source/segment.cpp` | Decoding and validating incoming packets |
| `src/source/send_buffer.cpp` | Send window, retransmission, congestion control |
| `src/source/receive_buffer.cpp` | Reordering and in-order delivery |
| `src/source/raw_socket.cpp` | Raw socket I/O |
| `src/source/url.cpp`, `http_response_parser.cpp` | Client-side HTTP parsing |
| `src/source/http_request_handler.cpp` | Server-side HTTP: request parsing, path mapping, response headers |
| `src/source/main_client.cpp`, `main_server.cpp` | Command line and network loops |
