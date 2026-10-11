CXX = g++
CXXFLAGS = -std=c++17 -O2 -Wall

# Point to the source files inside the src/ directory
CORE_SRC = src/tcp_connection.cpp src/send_buffer.cpp src/receive_buffer.cpp src/raw_socket.cpp src/logger.cpp src/utils.cpp

all: client_app server_app

server_app: src/main_server.cpp $(CORE_SRC)
	$(CXX) $(CXXFLAGS) src/main_server.cpp $(CORE_SRC) -o server_app

client_app: src/main_client.cpp $(CORE_SRC)
	$(CXX) $(CXXFLAGS) src/main_client.cpp $(CORE_SRC) -o client_app

clean:
	rm -f server_app client_app *.log downloaded_file.* output.html