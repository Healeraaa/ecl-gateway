#!/usr/bin/env python3
"""Multiple ECL-CAN node endpoints on one LC USB-CAN analyzer.

This tool is used for multi-channel concurrency tests.  It opens one
LC USB-CAN serial port (COM16 by default) and runs several NodeSession
endpoints on the same CAN bus.

Example:

    python -m tools.can_multi_node_sim --endpoints 1:0,2:1 \
        --port COM16 --duration-s 10 --log-frames

The endpoint format is ``node:session``.  Frames are routed by the node and
session fields in the CAN ID, so messages for one endpoint must not be
handled by another endpoint.

Periodic node-to-host stress example (periodic sending endpoint 2:0):

    python -m tools.can_multi_node_sim --endpoints 1:0,2:0 \
        --port COM16 --duration-s 3600 \
        --send-endpoint 2:0 --send-length 300 --send-interval-ms 2000
"""

import argparse
import logging
import sys

try:
    import serial
except ImportError:
    serial = None

try:
    from tools import proto
except ImportError:  # running as `python tools/can_multi_node_sim.py`
    import proto

try:
    from tools.can_node_sim import (
        LcStreamParser,
        NodeSimulator,
        encode_lc_can_frame,
        make_payload,
        monotonic_ms,
    )
except ImportError:  # running as `python tools/can_multi_node_sim.py`
    from can_node_sim import (
        LcStreamParser,
        NodeSimulator,
        encode_lc_can_frame,
        make_payload,
        monotonic_ms,
    )


def parse_endpoints(text):
    endpoints = []
    for item in text.split(","):
        node_text, session_text = item.strip().split(":", 1)
        node = int(node_text.strip(), 0)
        session = int(session_text.strip(), 0)
        proto.can_id(node, session, proto.NODE_TO_HOST)
        endpoints.append((node, session))

    if len(set(endpoints)) != len(endpoints):
        raise ValueError("duplicate endpoints")
    return endpoints


def build_parser():
    parser = argparse.ArgumentParser(
        description="ECL-CAN multi-endpoint PC simulator",
    )
    parser.add_argument(
        "--endpoints", default="1:0,2:0",
        help="comma-separated node:session list (default: 1:0,2:0)",
    )
    parser.add_argument("--port", default="COM16",
                        help="LC USB-CAN serial port (default: COM16)")
    parser.add_argument("--baud", type=int, default=9600,
                        help="LC USB CDC serial baud setting (default: 9600)")
    parser.add_argument("--window", type=int, default=4,
                        help="receive window 1..8 (default: 4)")
    parser.add_argument("--duration-s", type=float, default=0.0,
                        help="stop after N seconds; 0 means run until Ctrl+C")
    parser.add_argument("--send-endpoint", default=None,
                        help="endpoint node:session for periodic node->host sends")
    parser.add_argument("--send-length", type=int, default=300,
                        help="periodic send payload length (default: 300)")
    parser.add_argument("--send-interval-ms", type=int, default=0,
                        help="periodic send interval in ms; 0 disables")
    parser.add_argument("--send-delay-ms", type=int, default=1000,
                        help="delay before first periodic send (default: 1000 ms)")
    parser.add_argument("--log-frames", action="store_true")
    return parser


def main(argv=None):
    parser = build_parser()
    args = parser.parse_args(argv)

    if serial is None:
        parser.error("pyserial is not installed")
    if not 1 <= args.window <= 8:
        parser.error("window must be in 1..8")
    if args.duration_s < 0:
        parser.error("duration-s must be >= 0")
    if args.send_interval_ms < 0:
        parser.error("send-interval-ms must be >= 0")
    if args.send_delay_ms < 0:
        parser.error("send-delay-ms must be >= 0")
    if not 1 <= args.send_length <= proto.MAX_PAYLOAD:
        parser.error("send-length must be in 1..%d" % proto.MAX_PAYLOAD)

    try:
        endpoints = parse_endpoints(args.endpoints)
    except (TypeError, ValueError) as exc:
        parser.error("invalid endpoints: %s" % exc)

    send_endpoint = None
    if args.send_endpoint:
        try:
            send_endpoint = parse_endpoints(args.send_endpoint)[0]
        except (IndexError, TypeError, ValueError) as exc:
            parser.error("invalid send-endpoint: %s" % exc)
        if send_endpoint not in endpoints:
            parser.error("send-endpoint is not in endpoints")

    logging.basicConfig(
        level=logging.INFO,
        format="%(asctime)s %(name)s %(levelname)-5s %(message)s",
    )

    sims = []
    send_sim = None
    for node, session in endpoints:
        logger = logging.getLogger("node%ds%d" % (node, session))
        sim = NodeSimulator(
            node=node,
            session=session,
            window=args.window,
            logger=logger,
            log_frames=args.log_frames,
        )
        sims.append(sim)
        if send_endpoint == (node, session):
            send_sim = sim

    send_payload = None
    next_send_ms = args.send_delay_ms
    if send_sim is not None and args.send_interval_ms > 0:
        send_payload = make_payload(args.send_length, 17)

    port = serial.Serial()
    port.port = args.port
    port.baudrate = args.baud
    port.bytesize = serial.EIGHTBITS
    port.parity = serial.PARITY_NONE
    port.stopbits = serial.STOPBITS_ONE
    port.timeout = 0.005
    port.write_timeout = 1.0

    parser = LcStreamParser()
    port.open()
    try:
        port.dtr = True
        port.rts = True
    except Exception:
        pass
    port.reset_input_buffer()

    started = monotonic_ms()
    try:
        while True:
            now = monotonic_ms() - started
            if args.duration_s > 0 and now >= int(args.duration_s * 1000):
                break

            chunk = port.read(4096)
            if chunk:
                for frame in parser.feed(chunk):
                    for sim in sims:
                        sim.feed(frame, now)

            if (send_sim is not None and send_payload is not None and
                    send_sim.impl.tx is None and now >= next_send_ms):
                send_sim.send_message(send_payload, now)
                next_send_ms = now + args.send_interval_ms

            for sim in sims:
                for frame in sim.poll(now):
                    port.write(encode_lc_can_frame(frame))
                    port.flush()
    except KeyboardInterrupt:
        pass
    finally:
        port.close()

    return 0


if __name__ == "__main__":
    sys.exit(main())
