CXX = g++
CXXFLAGS = -std=c++17 -O2 -Wall -Wextra

SRC = src/source
TCP_SRC = $(SRC)/tcp_connection.cpp $(SRC)/segment.cpp $(SRC)/send_buffer.cpp $(SRC)/receive_buffer.cpp $(SRC)/logger.cpp $(SRC)/utils.cpp
NET_SRC = $(TCP_SRC) $(SRC)/raw_socket.cpp
CLIENT_HTTP_SRC = $(SRC)/url.cpp $(SRC)/http_response_parser.cpp
SERVER_HTTP_SRC = $(SRC)/http_request_handler.cpp
HEADERS = $(wildcard src/include/*.h)

.PHONY: all clean

all: client_app server_app

client_app: $(SRC)/main_client.cpp $(CLIENT_HTTP_SRC) $(NET_SRC) $(HEADERS)
	$(CXX) $(CXXFLAGS) $(filter %.cpp,$^) -o $@

server_app: $(SRC)/main_server.cpp $(SERVER_HTTP_SRC) $(NET_SRC) $(HEADERS)
	$(CXX) $(CXXFLAGS) $(filter %.cpp,$^) -o $@

clean:
	rm -f client_app server_app

# Local-only test targets, if present
-include tests/tests.mk
