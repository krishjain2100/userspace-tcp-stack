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

## Test

    make test             # unit tests and TCP simulation; a few seconds, no root or Linux needed
    make test-e2e         # real programs over raw sockets; needs Docker
    make test-bandwidth   # sharing a link with curl; needs Docker, takes about 4 minutes

* **Unit tests** check URL and HTTP parsing, packet decoding, and the send and receive buffers.
* **The TCP simulation** connects two real `TcpConnection` objects through a simulated link with
  delay, a limited queue and packet loss. It runs on a simulated clock, so it is fast and repeatable.
* **The end-to-end tests** build the four-machine network below from network namespaces, using the
  `netcfg/` scripts, and run the client and server against curl, wget and Python's web server.

## Results

Measured on 19 December 2026 in an Ubuntu 22.04 container, with the four machines below as network
namespaces on one computer.

**Correctness:** 116 unit checks, 32 TCP simulation checks and 49 end-to-end checks pass. The
end-to-end checks use real raw sockets against curl, wget and Python's web server, and include
1 MB downloads that arrive intact with 2% packet loss in each direction plus reordering. Downloads
of up to 5 MB were also checked across four separate QEMU virtual machines.

**Loss recovery:** time to send 1 MB over a simulated 10 Mbit/s link with a 20 ms round trip. Each
row is one fixed loss pattern; random loss varies a lot with which packets are lost.

| Condition | Time |
|---|---|
| No loss | 0.90 s |
| 10-packet router queue | 1.41 s |
| 20 packets lost in a row | 1.28 s |
| 2% random loss | 5.39 s |
| 5% random loss | 15.89 s |

**Sharing a link with curl:** combined share of this client and server while the same number of curl
downloads (Linux TCP, CUBIC) use the same link. 50% is an equal split. Three 20-second runs each.

| Link | Queue | Connections of each kind | Run 1 | Run 2 | Run 3 |
|---|---|---|---|---|---|
| 10 Mbit/s | 50 ms | 1 | 49% | 47% | 42% |
| 10 Mbit/s | 50 ms | 2 | 55% | 51% | 46% |
| 10 Mbit/s | 50 ms | 4 | 50% | 56% | 50% |
| 20 Mbit/s | 50 ms | 1 | 44% | 44% | 35% |
| 20 Mbit/s | 50 ms | 2 | 53% | 48% | 42% |
| 20 Mbit/s | 50 ms | 4 | 56% | 50% | 55% |
| 20 Mbit/s | 20 ms | 1 | 40% | 40% | 38% |
| 50 Mbit/s | 50 ms | 2 | 37% | 38% | 37% |

The share drops on the 50 Mbit/s link because, without window scaling, each connection is limited
to 64 KB per round trip.

Measured with GRO and GSO off. With both on, the average share falls from 46% to 39%.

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
| `tests/` | Unit tests, TCP simulation and end-to-end tests |
