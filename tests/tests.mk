UNIT_SRC = $(CLIENT_HTTP_SRC) $(SERVER_HTTP_SRC) $(SRC)/send_buffer.cpp $(SRC)/receive_buffer.cpp $(SRC)/segment.cpp $(SRC)/utils.cpp
TEST_HEADERS = $(wildcard tests/*.h)

.PHONY: test test-e2e test-bandwidth test-clean

tests/unit_tests: tests/unit_tests.cpp $(UNIT_SRC) $(HEADERS) $(TEST_HEADERS)
	$(CXX) $(CXXFLAGS) $(filter %.cpp,$^) -o $@

tests/tcp_simulation: tests/tcp_simulation.cpp $(TCP_SRC) $(HEADERS) $(TEST_HEADERS)
	$(CXX) $(CXXFLAGS) -include tests/fake_clock.h $(filter %.cpp,$^) -o $@

test: tests/unit_tests tests/tcp_simulation
	./tests/unit_tests
	./tests/tcp_simulation

test-e2e:
	./tests/e2e/run.sh

test-bandwidth:
	./tests/e2e/run.sh bandwidth.sh

clean: test-clean
test-clean:
	rm -f tests/unit_tests tests/tcp_simulation
