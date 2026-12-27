#!/usr/bin/env python3
"""Node simulator that injects one CTS fault for NACK/ABORT tests.

The first CTS sent by the node is replaced with either a retryable NACK
(sequence error) or an ABORT.  Use it with ecl_can_tx_test to verify the
host TX error/retry path.

Examples:

    python -m tools.can_fault_node_sim --mode nack --node 1 --session 0

    python -m tools.can_fault_node_sim --mode abort --node 1 --session 0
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
except ImportError:  # running as `python tools/can_fault_node_sim.py`
    import proto

try:
    from tools.can_node_sim import (
        LcStreamParser,
        NodeSimulator,
        encode_lc_can_frame,
        monotonic_ms,
    )
except ImportError:  # running as `python tools/can_fault_node_sim.py`
    from can_node_sim import (
        LcStreamParser,
        NodeSimulator,
        encode_lc_can_frame,
        monotonic_ms,
    )


def build_parser():
    parser = argparse.ArgumentParser(
        description="ECL-CAN node simulator with one NACK/ABORT injection",
    )
    parser.add_argument("--mode", choices=("nack", "abort"), required=True)
    parser.add_argument("--node", type=int, default=1)
    parser.add_argument("--session", type=int, default=0)
    parser.add_argument("--port", default="COM16")
    parser.add_argument("--baud", type=int, default=9600)
    parser.add_argument("--window", type=int, default=4)
    parser.add_argument("--duration-s", type=float, default=8.0)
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

    logging.basicConfig(
        level=logging.INFO,
        format="%(asctime)s %(name)s %(levelname)-5s %(message)s",
    )
    logger = logging.getLogger("faultsim")

    sim = NodeSimulator(
        node=args.node,
        session=args.session,
        window=args.window,
        logger=logger,
        log_frames=args.log_frames,
    )

    port = serial.Serial()
    port.port = args.port
    port.baudrate = args.baud
    port.bytesize = serial.EIGHTBITS
    port.parity = serial.PARITY_NONE
    port.stopbits = serial.STOPBITS_ONE
    port.timeout = 0.005
    port.write_timeout = 1.0

    stream_parser = LcStreamParser()
    injected = False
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
                for frame in stream_parser.feed(chunk):
                    sim.feed(frame, now)

            for frame in sim.poll(now):
                if not injected:
                    parsed = proto.parse_frame(frame.can_id, frame.data)
                    if (isinstance(parsed, proto.ParsedControlFrame) and
                            parsed.control == proto.ControlType.CTS):
                        if args.mode == "nack":
                            data = proto.build_ctrl(
                                args.node, args.session, proto.HOST_TO_NODE,
                                proto.ControlType.NACK,
                                next_seq=1, window=args.window, status=2,
                            )
                        else:
                            data = proto.build_ctrl(
                                args.node, args.session, proto.HOST_TO_NODE,
                                proto.ControlType.ABORT,
                                status=5,
                            )
                        frame = proto.CanFrame(frame.can_id, data)
                        injected = True
                        logger.warning("inject %s for first CTS", args.mode)
                port.write(encode_lc_can_frame(frame))
                port.flush()
    except KeyboardInterrupt:
        pass
    finally:
        port.close()

    return 0


if __name__ == "__main__":
    sys.exit(main())
