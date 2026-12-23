CXX ?= g++
FLAGS := -std=c++17 -O2 -fPIC -shared -fvisibility=hidden -Wall -Wextra -Iinclude -Ithird_party
SRC := src/harmonic_link.cpp src/notes.cpp src/screen.cpp src/formats.cpp
.PHONY: all native arm64 test clean
all: native
native:
	mkdir -p build/native
	$(CXX) $(FLAGS) $(SRC) -o build/native/Harmonic_Link.clap
arm64:
	mkdir -p build/arm64
	$(ARM_CXX) $(FLAGS) $(SRC) -o build/arm64/Harmonic_Link.clap
test: native
	$(CXX) -std=c++17 -O2 -Wall -Wextra -Ithird_party -Iinclude tests/test.cpp -ldl -o build/test
	./build/test build/native/Harmonic_Link.clap
clean:
	rm -rf build
