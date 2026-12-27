#!/usr/bin/env python3
"""Minimal EC-ECL USB service Unix-socket client."""

import argparse
import socket
import sys
import time


def main(argv=None):
    parser = argparse.ArgumentParser(description="Read JSON Lines from ecl-usb-service")
    parser.add_argument("--socket", default="/run/ecl-gateway/usb.sock")
    parser.add_argument("--max-lines", type=int, default=0,
                        help="stop after N lines; 0 means until timeout/EOF")
    parser.add_argument("--timeout", type=float, default=5.0,
                        help="overall timeout in seconds")
    args = parser.parse_args(argv)
    if args.max_lines < 0 or args.timeout < 0:
        parser.error("max-lines and timeout must be >= 0")

    sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    sock.settimeout(args.timeout)
    try:
        sock.connect(args.socket)
    except OSError as exc:
        sys.stderr.write("connect(%s): %s\n" % (args.socket, exc))
        return 1

    deadline = time.monotonic() + args.timeout
    buffer = b""
    lines = 0
    try:
        while time.monotonic() < deadline:
            remaining = deadline - time.monotonic()
            sock.settimeout(max(0.01, remaining))
            try:
                chunk = sock.recv(65536)
            except socket.timeout:
                break
            if not chunk:
                break
            buffer += chunk
            while b"\n" in buffer:
                line, buffer = buffer.split(b"\n", 1)
                if line:
                    sys.stdout.write(line.decode("utf-8", errors="replace") + "\n")
                    sys.stdout.flush()
                    lines += 1
                    if args.max_lines and lines >= args.max_lines:
                        return 0
        sys.stderr.write("timeout after %.1f s\n" % args.timeout)
        return 2
    finally:
        sock.close()


if __name__ == "__main__":
    sys.exit(main())
