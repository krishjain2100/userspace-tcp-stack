CXX = g++
CXXFLAGS = -std=c++17 -O2 -Wall

# Point to the source files inside the src/ directory
CORE_SRC = src/source/tcp_connection.cpp src/source/send_buffer.cpp src/source/receive_buffer.cpp src/source/raw_socket.cpp src/source/logger.cpp src/source/utils.cpp

all: client_app server_app

server_app: src/source/main_server.cpp $(CORE_SRC)
	$(CXX) $(CXXFLAGS) src/source/main_server.cpp $(CORE_SRC) -o server_app

client_app: src/source/main_client.cpp $(CORE_SRC)
	$(CXX) $(CXXFLAGS) src/source/main_client.cpp $(CORE_SRC) -o client_app

clean:
	rm -f server_app client_app *.log downloaded_file.* output.html