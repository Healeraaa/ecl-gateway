# ecl-usb-service: EC-ECL USB CDC reader and JSON Lines Unix socket publisher.
#
#   make -C usb-service
#   make -C usb-service clean
#
# Cross compilation example (use the board SDK toolchain):
#   make -C usb-service CXX=/path/to/aarch64-buildroot-linux-gnu-g++

CXX ?= g++
CXXFLAGS ?= -O2 -g
SERVICE_FLAGS := -std=c++17 -Wall -Wextra -Werror

TARGET := ../build/ecl-usb-service

.PHONY: all clean

all: $(TARGET)

$(TARGET): main.cpp usb_service.cpp serial_device.cpp \
	usb_service.hpp serial_device.hpp \
	../protocol/protocol_parser.cpp ../protocol/crc16.cpp \
	../protocol/protocol_parser.hpp ../protocol/crc16.hpp
	@mkdir -p ../build
	$(CXX) $(SERVICE_FLAGS) $(CXXFLAGS) -I../protocol -o $@ \
		main.cpp usb_service.cpp serial_device.cpp \
		../protocol/protocol_parser.cpp ../protocol/crc16.cpp

clean:
	rm -f $(TARGET)
