# Tests for everything that doesn't need the device.
#   make -C test/host        the client, the hold timer and the door page's logic
#   make -C test/host sim    the client against two RelayControl simulators (needs Node, and
#                            RelayControl beside this repo or at RELAYCONTROL=/path)
ROOT     := ../..
CC       ?= cc
CXX      ?= c++
SAN      := -fsanitize=address,undefined -fno-sanitize-recover=all
WARN     := -Wall -Wextra -Werror
INC      := -I$(ROOT)/lib/rc_client -I$(ROOT)/lib/cjson -I$(ROOT)/src
CFLAGS   := -std=gnu11 -O1 -g $(SAN) $(WARN) $(INC)
CXXFLAGS := -std=gnu++17 -O1 -g $(SAN) $(WARN) $(INC)
RELAYCONTROL ?= $(ROOT)/../RelayControl

LIB  := build/rc_client.o build/rc_http.o build/rc_sha256.o build/cJSON.o
HDRS := $(wildcard $(ROOT)/lib/*/*.h $(ROOT)/src/*.h)

.PHONY: test sim clean
test: build/host_tests
	./build/host_tests

sim: build/rc_remote
	RELAYCONTROL=$(abspath $(RELAYCONTROL)) RC_REMOTE=$(abspath build/rc_remote) node --test sim.test.mjs

build/host_tests: build/test_main.o build/door_view.o $(LIB)
	$(CXX) $(CXXFLAGS) -o $@ $^ -lm
build/rc_remote: build/rc_remote.o $(LIB)
	$(CC) $(CFLAGS) -o $@ $^ -lm

build/%.o: $(ROOT)/lib/rc_client/%.c $(HDRS) | build
	$(CC) $(CFLAGS) -c -o $@ $<
build/cJSON.o: $(ROOT)/lib/cjson/cJSON.c | build
	$(CC) -O1 -g $(SAN) -c -o $@ $<
build/door_view.o: $(ROOT)/src/door_view.cpp $(HDRS) | build
	$(CXX) $(CXXFLAGS) -c -o $@ $<
build/test_main.o: test_main.cpp $(HDRS) | build
	$(CXX) $(CXXFLAGS) -c -o $@ $<
build/rc_remote.o: rc_remote.c $(HDRS) | build
	$(CC) $(CFLAGS) -c -o $@ $<
build:
	mkdir -p build

clean:
	rm -rf build
