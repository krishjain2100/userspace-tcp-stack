CXX = g++
CXXFLAGS = -std=c++17 -O2 -Wall

# List all your shared TCP engine files here
# (Remove utils.cpp if your checksum function is inside another file)
CORE_SRC = tcp_connection.cpp send_buffer.cpp receive_buffer.cpp raw_socket.cpp logger.cpp utils.cpp

all: server client

server: main_server.cpp $(CORE_SRC)
	$(CXX) $(CXXFLAGS) main_server.cpp $(CORE_SRC) -o server

client: main_client.cpp $(CORE_SRC)
	$(CXX) $(CXXFLAGS) main_client.cpp $(CORE_SRC) -o client

clean:
	rm -f server client *.log downloaded_file.*