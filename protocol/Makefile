# EC-ECL 原解析器的本地 C++ 测试。
#
# 在项目根目录执行：
#   make -C protocol test
#   make -C protocol clean

CXX ?= g++
CXXFLAGS ?= -O2 -g
PROTOCOL_FLAGS := -std=c++17 -Wall -Wextra -Werror

TEST_BIN := ../build/protocol_parser_test

.PHONY: all test clean

all: test

test: $(TEST_BIN)
	./$(TEST_BIN)

$(TEST_BIN): ../tests/protocol_parser_test.cpp protocol_parser.cpp crc16.cpp protocol_parser.hpp crc16.hpp
	@mkdir -p ../build
	$(CXX) $(PROTOCOL_FLAGS) $(CXXFLAGS) -I. -o $@ \
		../tests/protocol_parser_test.cpp protocol_parser.cpp crc16.cpp

clean:
	rm -f $(TEST_BIN)
