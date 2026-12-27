#!/usr/bin/env python3
"""PTY-based EC-ECL USB CDC simulator for local integration tests."""

import argparse
import binascii
import os
import pty
import signal
import struct
import sys
import time


def make_frame(device_id, frequency_hz, timestamp_ms, values):
    body = bytearray([0x55, 0xAA])
    body += struct.pack("<H", 19 + 4 * len(values))
    body.append(device_id)
    body += struct.pack("<IIH", frequency_hz, timestamp_ms, len(values))
    for value in values:
        body += struct.pack("<f", value)
    body += struct.pack("<H", binascii.crc_hqx(body, 0xFFFF))
    body += b"\r\n"
    return bytes(body)


def main(argv=None):
    parser = argparse.ArgumentParser(description="EC-ECL PTY USB CDC simulator")
    parser.add_argument("--link", default="/tmp/ecl-usb-sim/ttyACM0")
    parser.add_argument("--interval-ms", type=int, default=100)
    parser.add_argument("--duration-s", type=float, default=0.0)
    parser.add_argument("--device-id", type=int, default=2)
    parser.add_argument("--frequency-hz", type=int, default=1000)
    parser.add_argument("--value-count", type=int, default=6)
    args = parser.parse_args(argv)
    if args.interval_ms <= 0 or args.duration_s < 0 or args.value_count <= 0:
        parser.error("invalid interval/duration/value-count")

    parent = os.path.dirname(args.link)
    if parent and not os.path.isdir(parent):
        os.makedirs(parent)
    if os.path.lexists(args.link):
        os.unlink(args.link)

    master_fd, slave_fd = pty.openpty()
    slave_name = os.ttyname(slave_fd)
    os.symlink(slave_name, args.link)
    sys.stderr.write("ecl-usb-sim: %s -> %s\n" % (args.link, slave_name))
    sys.stderr.flush()

    stopped = [False]

    def handle_signal(signum, frame):
        stopped[0] = True

    signal.signal(signal.SIGTERM, handle_signal)
    signal.signal(signal.SIGINT, handle_signal)

    started = time.monotonic()
    sequence = 0
    values = [float(i + 1) / 10.0 for i in range(args.value_count)]
    try:
        while not stopped[0]:
            if args.duration_s > 0 and time.monotonic() - started >= args.duration_s:
                break
            frame = make_frame(args.device_id, args.frequency_hz, sequence * args.interval_ms, values)
            view = memoryview(frame)
            while view:
                written = os.write(master_fd, view)
                view = view[written:]
            sequence += 1
            time.sleep(args.interval_ms / 1000.0)
    finally:
        if os.path.lexists(args.link):
            try:
                os.unlink(args.link)
            except OSError:
                pass
        os.close(master_fd)
        os.close(slave_fd)
    return 0


if __name__ == "__main__":
    sys.exit(main())
