#!/usr/bin/env python3
"""ECL-CAN v0.1 PC-side node simulator.

This script connects a NodeSession to a physical CAN interface.  The
CAN_LIN_Tool V5.0 USB-CAN analyzer uses a vendor-specific 20-byte protocol
over USB CDC (COM16 at 9600 baud); other adapters can use python-can.  It also
has an in-process loopback mode for offline tests.

Examples
--------
LC USB-CAN analyzer over USB CDC (requires pyserial):

    python -m tools.can_node_sim --transport lc-serial --port COM16 \
        --node 1 --session 0

    python -m tools.can_node_sim --transport lc-serial --port COM16 \
        --send-hex 0102030405060708090A --send-delay-ms 1000

    python -m tools.can_node_sim --transport lc-serial --port COM16 \
        --send-length 8211 --send-delay-ms 1000

Linux SocketCAN (interface must be configured with `ip link` first):

    python3 tools/can_node_sim.py \
        --transport python-can --interface socketcan --channel can0

Common USB-CAN backends supported by python-can:

    python3 tools/can_node_sim.py --interface gs_usb --channel 0 --bitrate 500000
    python3 tools/can_node_sim.py --interface slcan --channel COM17 --bitrate 500000
    python3 tools/can_node_sim.py --interface pcan --channel PCAN_USBBUS1 --bitrate 500000

Offline protocol self-test (no hardware, no pyserial/python-can needed):

    python3 tools/can_node_sim.py --transport loopback --loopback-length 300

The node acts as one (node, session) endpoint.  It receives FIRST/CONT
frames from the RK3568 host, returns CTS/ACK automatically, supports one
active node-to-host message via --send-hex or --send-length, and logs message
length, SHA-256, CRC32 and elapsed time.
"""

import argparse
import hashlib
import logging
import re
import sys
import time
import zlib
from typing import List, NamedTuple, Optional

try:
    from tools import proto
except ImportError:  # running as `python tools/can_node_sim.py`
    import proto


LOG = logging.getLogger("can_node_sim")

LC_HEADER = 0x01
LC_FRAME_SIZE = 20
LC_ID_OFFSET = 1
LC_ATTR1_OFFSET = 9
LC_ATTR2_OFFSET = 10
LC_DLC_OFFSET = 11
LC_DATA_OFFSET = 12


def monotonic_ms():
    return int(time.monotonic() * 1000)


def make_payload(length, seed):
    return bytes(((i * seed + 0x3C) & 0xFF) for i in range(length))


def payload_hashes(payload):
    return (
        hashlib.sha256(payload).hexdigest(),
        zlib.crc32(payload) & 0xFFFFFFFF,
    )


class MessageRecord(NamedTuple):
    direction: str
    payload: bytes
    length: int
    sha256: str
    crc32: int
    elapsed_ms: int


def encode_lc_can_frame(frame):
    """Encode one CAN frame for the LC USB-CAN 20-byte fixed protocol.

    Observed on the vendor CAN_LIN_Tool V5.0:
        01 | 8-byte ID field | 2 attribute bytes | DLC | 8 data bytes

    ECL-CAN uses standard 11-bit data frames, so the ID is stored in the
    low four bytes (little-endian), the two attribute bytes are 0, and the
    remaining ID bytes are zero.
    """

    can_id = int(frame.can_id)
    data = bytes(frame.data)
    if not 0 <= can_id <= 0x7FF:
        raise ValueError("LC protocol backend only supports standard CAN IDs")
    if len(data) != 8:
        raise ValueError("ECL-CAN frames must carry exactly 8 data bytes")

    packet = bytearray(LC_FRAME_SIZE)
    packet[0] = LC_HEADER
    packet[LC_ID_OFFSET:LC_ID_OFFSET + 4] = can_id.to_bytes(4, "little")
    packet[LC_ATTR1_OFFSET] = 0
    packet[LC_ATTR2_OFFSET] = 0
    packet[LC_DLC_OFFSET] = len(data)
    packet[LC_DATA_OFFSET:LC_DATA_OFFSET + len(data)] = data
    return bytes(packet)


def decode_lc_can_frame(packet):
    """Decode one 20-byte LC protocol frame, or return None if unsupported."""

    packet = bytes(packet)
    if len(packet) != LC_FRAME_SIZE or packet[0] != LC_HEADER:
        return None
    if packet[LC_ATTR1_OFFSET] != 0 or packet[LC_ATTR2_OFFSET] != 0:
        return None

    dlc = packet[LC_DLC_OFFSET]
    if not 0 <= dlc <= 8:
        return None
    can_id = int.from_bytes(packet[LC_ID_OFFSET:LC_ID_OFFSET + 4], "little")
    if can_id > 0x7FF:
        return None
    data = packet[LC_DATA_OFFSET:LC_DATA_OFFSET + dlc]
    return proto.CanFrame(can_id, data)


class LcStreamParser(object):
    """Reassemble 20-byte LC frames from a byte stream."""

    def __init__(self):
        self.buffer = bytearray()

    def feed(self, chunk):
        self.buffer.extend(chunk)
        frames = []
        while len(self.buffer) >= LC_FRAME_SIZE:
            if self.buffer[0] != LC_HEADER:
                try:
                    position = self.buffer.index(LC_HEADER, 1)
                except ValueError:
                    self.buffer.clear()
                    break
                del self.buffer[:position]
                continue

            packet = bytes(self.buffer[:LC_FRAME_SIZE])
            del self.buffer[:LC_FRAME_SIZE]
            frame = decode_lc_can_frame(packet)
            if frame is not None:
                frames.append(frame)
        return frames


class DropPolicy(object):
    """Deterministic packet-loss injection for tests."""

    def __init__(self, node, session, recv_direction,
                 drop_ack_once=False, drop_cts_once=False, drop_cont_once=False,
                 drop_ack_every=0, drop_cts_every=0, drop_cont_every=0,
                 drop_incoming_ack_once=False,
                 logger=None):
        self.node = node
        self.session = session
        self.recv_direction = recv_direction
        self.drop_ack_once = drop_ack_once
        self.drop_cts_once = drop_cts_once
        self.drop_cont_once = drop_cont_once
        self.drop_ack_every = drop_ack_every
        self.drop_cts_every = drop_cts_every
        self.drop_cont_every = drop_cont_every
        self.drop_incoming_ack_once = drop_incoming_ack_once
        self.log = logger or LOG

        self.ack_count = 0
        self.cts_count = 0
        self.cont_count = 0
        self.ack_once_used = False
        self.cts_once_used = False
        self.cont_once_used = False
        self.incoming_ack_once_used = False

    def outgoing(self, frame, now_ms):
        parsed = proto.parse_frame(frame.can_id, frame.data)
        if not isinstance(parsed, proto.ParsedControlFrame):
            return False

        drop = False
        if parsed.control == proto.ControlType.ACK:
            self.ack_count += 1
            if self.drop_ack_once and not self.ack_once_used:
                self.ack_once_used = True
                drop = True
            if self.drop_ack_every and self.ack_count % self.drop_ack_every == 0:
                drop = True
        elif parsed.control == proto.ControlType.CTS:
            self.cts_count += 1
            if self.drop_cts_once and not self.cts_once_used:
                self.cts_once_used = True
                drop = True
            if self.drop_cts_every and self.cts_count % self.drop_cts_every == 0:
                drop = True

        if drop:
            self.log.warning("DROP outgoing %s at %d ms", parsed.control.name,
                             now_ms)
        return drop

    def incoming(self, frame, now_ms):
        parsed = proto.parse_frame(frame.can_id, frame.data)
        if isinstance(parsed, proto.ParsedControlFrame):
            if (parsed.node != self.node or
                    parsed.session != self.session or
                    parsed.direction != self.recv_direction or
                    parsed.control != proto.ControlType.ACK):
                return False

            if self.drop_incoming_ack_once and not self.incoming_ack_once_used:
                self.incoming_ack_once_used = True
                self.log.warning("DROP incoming ACK at %d ms", now_ms)
                return True
            return False

        if not isinstance(parsed, proto.ParsedDataFrame):
            return False
        if parsed.is_first:
            return False
        if (parsed.node != self.node or
                parsed.session != self.session or
                parsed.direction != self.recv_direction):
            return False

        self.cont_count += 1
        drop = False
        if self.drop_cont_once and not self.cont_once_used:
            self.cont_once_used = True
            drop = True
        if self.drop_cont_every and self.cont_count % self.drop_cont_every == 0:
            drop = True

        if drop:
            self.log.warning("DROP incoming CONT seq=%d at %d ms",
                             parsed.seq, now_ms)
        return drop


class NodeSimulator(object):
    """Protocol-level NodeSession wrapper with logging and loss injection."""

    def __init__(self, node=1, session=0,
                 window=proto.DEFAULT_WINDOW,
                 max_retries=proto.MAX_RETRIES,
                 cts_timeout_ms=proto.CTS_TIMEOUT_MS,
                 ack_timeout_ms=proto.ACK_TIMEOUT_MS,
                 assembly_timeout_ms=proto.ASSEMBLY_TIMEOUT_MS,
                 completed_cache_ms=proto.COMPLETED_CACHE_MS,
                 drop_policy=None,
                 active_payload=None,
                 active_delay_ms=1000,
                 logger=None,
                 log_frames=False):
        self.node = node
        self.session_id = session
        self.log = logger or LOG
        self.drop_policy = drop_policy
        self.log_frames = log_frames

        self.impl = proto.NodeSession(
            node=node,
            session=session,
            window=window,
            max_retries=max_retries,
            cts_timeout_ms=cts_timeout_ms,
            ack_timeout_ms=ack_timeout_ms,
            assembly_timeout_ms=assembly_timeout_ms,
            completed_cache_ms=completed_cache_ms,
        )

        self.rx_records = []
        self.tx_records = []
        self._rx_first_ms = None
        self._tx_handle = None
        self._tx_start_ms = 0

        self._active_payload = active_payload
        self._active_delay_ms = active_delay_ms
        self._active_due_ms = None
        self._active_started = False

    # -- public API ---------------------------------------------------------

    def send_message(self, payload, now_ms):
        handle = self.impl.send_message(payload, now_ms)
        self._tx_handle = handle
        self._tx_start_ms = now_ms
        sha256_hex, crc32 = payload_hashes(bytes(payload))
        self.log.info(
            "TX start: len=%d sha256=%s crc32=%08x",
            len(payload), sha256_hex, crc32,
        )
        return handle

    def feed(self, frame, now_ms):
        if self.log_frames:
            self.log.info("RX frame: id=0x%03X data=%s",
                          frame.can_id, frame.data.hex())

        if (self.drop_policy is not None and
                self.drop_policy.incoming(frame, now_ms)):
            return

        parsed = proto.parse_frame(frame.can_id, frame.data)
        if (isinstance(parsed, proto.ParsedDataFrame) and
                parsed.is_first and
                parsed.node == self.node and
                parsed.session == self.session_id and
                parsed.direction == self.impl.recv_direction and
                self.impl.rx is None):
            self._rx_first_ms = now_ms

        before = len(self.impl.received)
        self.impl.feed(frame, now_ms)

        while len(self.impl.received) > before:
            payload = self.impl.received.pop(0)
            elapsed = 0
            if self._rx_first_ms is not None:
                elapsed = max(0, now_ms - self._rx_first_ms)
            self._rx_first_ms = None
            self._record_rx(payload, elapsed, now_ms)

        if self.impl.rx is None:
            # single frame completed, invalid FIRST, duplicate-only, or
            # a frame that was not accepted; no assembly is pending.
            self._rx_first_ms = None

    def poll(self, now_ms):
        self._maybe_start_active(now_ms)
        self._check_tx_complete(now_ms)

        frames = self.impl.poll(now_ms)

        if self.impl.rx is None:
            self._rx_first_ms = None

        outgoing = []
        for frame in frames:
            if self.log_frames:
                self.log.info("TX frame: id=0x%03X data=%s",
                              frame.can_id, frame.data.hex())
            if (self.drop_policy is not None and
                    self.drop_policy.outgoing(frame, now_ms)):
                continue
            outgoing.append(frame)

        self._check_tx_complete(now_ms)
        return outgoing

    # -- internals ----------------------------------------------------------

    def _maybe_start_active(self, now_ms):
        if self._active_payload is None or self._active_started:
            return
        if self._active_due_ms is None:
            self._active_due_ms = now_ms + self._active_delay_ms
        if now_ms < self._active_due_ms:
            return
        if self.impl.tx is not None:
            return

        self.send_message(self._active_payload, now_ms)
        self._active_started = True

    def _check_tx_complete(self, now_ms):
        handle = self._tx_handle
        if handle is None or not handle.done:
            return

        elapsed = max(0, now_ms - self._tx_start_ms)
        sha256_hex, crc32 = payload_hashes(handle.payload)
        if handle.error is None:
            self.log.info(
                "TX complete: len=%d sha256=%s crc32=%08x elapsed_ms=%d",
                len(handle.payload), sha256_hex, crc32, elapsed,
            )
            self.tx_records.append(MessageRecord(
                direction="node->host",
                payload=bytes(handle.payload),
                length=len(handle.payload),
                sha256=sha256_hex,
                crc32=crc32,
                elapsed_ms=elapsed,
            ))
        else:
            self.log.error(
                "TX failed: len=%d error=%s elapsed_ms=%d",
                len(handle.payload), handle.error, elapsed,
            )
        self._tx_handle = None

    def _record_rx(self, payload, elapsed_ms, now_ms):
        sha256_hex, crc32 = payload_hashes(payload)
        self.log.info(
            "RX complete: len=%d sha256=%s crc32=%08x elapsed_ms=%d",
            len(payload), sha256_hex, crc32, elapsed_ms,
        )
        self.rx_records.append(MessageRecord(
            direction="host->node",
            payload=bytes(payload),
            length=len(payload),
            sha256=sha256_hex,
            crc32=crc32,
            elapsed_ms=elapsed_ms,
        ))


# ---------------------------------------------------------------------------
# Transport: python-can
# ---------------------------------------------------------------------------

def _can_channel(value):
    # python-can interfaces such as gs_usb expect an integer channel; most
    # other interfaces expect strings (can0, COM17, PCAN_USBBUS1, ...).
    if value.isdigit():
        return int(value)
    return value


def run_python_can(args, logger):
    try:
        import can
    except ImportError:
        logger.error(
            "python-can is not installed. Install it on the PC with "
            "'pip install python-can', or use --transport loopback for "
            "an offline protocol self-test."
        )
        return 2

    kwargs = {
        "interface": args.interface,
        "channel": _can_channel(args.channel),
    }
    if args.interface not in ("socketcan", "virtual") and args.bitrate:
        kwargs["bitrate"] = args.bitrate

    bus = None
    try:
        bus = can.Bus(**kwargs)
        logger.info("CAN bus opened: interface=%s channel=%s bitrate=%s",
                    args.interface, args.channel, args.bitrate)

        drop_policy = DropPolicy(
            node=args.node,
            session=args.session,
            recv_direction=proto.HOST_TO_NODE,
            drop_ack_once=args.drop_ack_once,
            drop_cts_once=args.drop_cts_once,
            drop_cont_once=args.drop_cont_once,
            drop_ack_every=args.drop_ack_every,
            drop_cts_every=args.drop_cts_every,
            drop_cont_every=args.drop_cont_every,
            logger=logger,
        )
        sim = NodeSimulator(
            node=args.node,
            session=args.session,
            window=args.window,
            max_retries=args.max_retries,
            cts_timeout_ms=args.cts_timeout_ms,
            ack_timeout_ms=args.ack_timeout_ms,
            assembly_timeout_ms=args.assembly_timeout_ms,
            drop_policy=drop_policy,
            active_payload=args.send_hex,
            active_delay_ms=args.send_delay_ms,
            logger=logger,
            log_frames=args.log_frames,
        )

        started = monotonic_ms()
        while True:
            now = monotonic_ms() - started

            if args.duration_s > 0 and now >= int(args.duration_s * 1000):
                break

            msg = bus.recv(timeout=args.poll_interval_ms / 1000.0)
            if msg is not None:
                if (msg.is_error_frame or msg.is_remote_frame or
                        msg.is_extended_id or getattr(msg, "is_fd", False) or
                        len(msg.data) != 8):
                    logger.warning(
                        "ignored non-ECL-CAN frame: id=0x%X len=%d "
                        "extended=%s remote=%s error=%s fd=%s",
                        msg.arbitration_id, len(msg.data),
                        msg.is_extended_id, msg.is_remote_frame,
                        msg.is_error_frame, getattr(msg, "is_fd", False),
                    )
                else:
                    sim.feed(
                        proto.CanFrame(msg.arbitration_id, bytes(msg.data)),
                        now,
                    )

            for frame in sim.poll(now):
                try:
                    bus.send(can.Message(
                        arbitration_id=frame.can_id,
                        data=frame.data,
                        is_extended_id=False,
                    ))
                except Exception as exc:
                    logger.error("CAN send failed: %s", exc)

        return 0
    except KeyboardInterrupt:
        logger.info("interrupted")
        return 0
    except Exception as exc:
        logger.error("CAN transport error: %s", exc)
        return 1
    finally:
        if bus is not None:
            try:
                bus.shutdown()
            except Exception:
                pass


# ---------------------------------------------------------------------------
# Transport: LC USB-CAN USB CDC 20-byte fixed protocol
# ---------------------------------------------------------------------------

def run_lc_serial(args, logger):
    try:
        import serial
    except ImportError:
        logger.error(
            "pyserial is not installed. Install it with "
            "'python -m pip install pyserial', or use --transport loopback "
            "for an offline protocol self-test."
        )
        return 2

    drop_policy = DropPolicy(
        node=args.node,
        session=args.session,
        recv_direction=proto.HOST_TO_NODE,
        drop_ack_once=args.drop_ack_once,
        drop_cts_once=args.drop_cts_once,
        drop_cont_once=args.drop_cont_once,
        drop_ack_every=args.drop_ack_every,
        drop_cts_every=args.drop_cts_every,
        drop_cont_every=args.drop_cont_every,
        drop_incoming_ack_once=args.drop_incoming_ack_once,
        logger=logger,
    )
    sim = NodeSimulator(
        node=args.node,
        session=args.session,
        window=args.window,
        max_retries=args.max_retries,
        cts_timeout_ms=args.cts_timeout_ms,
        ack_timeout_ms=args.ack_timeout_ms,
        assembly_timeout_ms=args.assembly_timeout_ms,
        drop_policy=drop_policy,
        active_payload=args.send_hex,
        active_delay_ms=args.send_delay_ms,
        logger=logger,
        log_frames=args.log_frames,
    )

    port = serial.Serial()
    port.port = args.port
    port.baudrate = args.baud
    port.bytesize = serial.EIGHTBITS
    port.parity = serial.PARITY_NONE
    port.stopbits = serial.STOPBITS_ONE
    port.timeout = args.poll_interval_ms / 1000.0
    port.write_timeout = 1.0

    try:
        port.open()
        try:
            port.dtr = True
            port.rts = True
        except Exception:
            pass
        port.reset_input_buffer()
        logger.info(
            "LC USB-CAN opened: port=%s baud=%s baud (USB CDC), "
            "protocol=20-byte fixed, ECL standard CAN",
            args.port, args.baud,
        )

        parser = LcStreamParser()
        started = monotonic_ms()
        while True:
            now = monotonic_ms() - started
            if args.duration_s > 0 and now >= int(args.duration_s * 1000):
                break

            chunk = port.read(4096)
            if chunk:
                for frame in parser.feed(chunk):
                    sim.feed(frame, now)

            for frame in sim.poll(now):
                try:
                    packet = encode_lc_can_frame(frame)
                    port.write(packet)
                    port.flush()
                except Exception as exc:
                    logger.error("LC CAN send failed: %s", exc)

        return 0
    except KeyboardInterrupt:
        logger.info("interrupted")
        return 0
    except Exception as exc:
        logger.error("LC serial transport error: %s", exc)
        return 1
    finally:
        try:
            port.close()
        except Exception:
            pass


# ---------------------------------------------------------------------------
# Offline loopback self-test
# ---------------------------------------------------------------------------

def _pump_loopback(host, sim, handles, start_ms, max_ms=300000):
    now = start_ms
    while any(not handle.done for handle in handles):
        if now - start_ms >= max_ms:
            raise RuntimeError(
                "loopback timeout; handles=%r" %
                [(h.done, h.error) for h in handles]
            )

        host_frames = host.poll(now)
        sim_frames = sim.poll(now)
        for frame in host_frames:
            sim.feed(frame, now)
        for frame in sim_frames:
            host.feed(frame, now)
        now += 1
    return now


def run_loopback(args, logger):
    payload1 = make_payload(args.loopback_length, 17)
    payload2 = make_payload(args.loopback_length, 29)

    drop_policy = DropPolicy(
        node=args.node,
        session=args.session,
        recv_direction=proto.HOST_TO_NODE,
        drop_ack_once=args.drop_ack_once,
        drop_cts_once=args.drop_cts_once,
        drop_cont_once=args.drop_cont_once,
        drop_ack_every=args.drop_ack_every,
        drop_cts_every=args.drop_cts_every,
        drop_cont_every=args.drop_cont_every,
        drop_incoming_ack_once=args.drop_incoming_ack_once,
        logger=logger,
    )

    host = proto.HostSession(
        node=args.node,
        session=args.session,
        window=args.window,
        max_retries=args.max_retries,
        cts_timeout_ms=args.cts_timeout_ms,
        ack_timeout_ms=args.ack_timeout_ms,
        assembly_timeout_ms=args.assembly_timeout_ms,
    )
    sim = NodeSimulator(
        node=args.node,
        session=args.session,
        window=args.window,
        max_retries=args.max_retries,
        cts_timeout_ms=args.cts_timeout_ms,
        ack_timeout_ms=args.ack_timeout_ms,
        assembly_timeout_ms=args.assembly_timeout_ms,
        drop_policy=drop_policy,
        active_payload=None,
        logger=logger,
        log_frames=args.log_frames,
    )

    now = 0
    try:
        host_handle = host.send_message(payload1, now)
        now = _pump_loopback(host, sim, [host_handle], now)
        if (len(sim.rx_records) != 1 or
                sim.rx_records[0].payload != payload1):
            logger.error("loopback host->node failed")
            return 1

        node_handle = sim.send_message(payload2, now)
        now = _pump_loopback(host, sim, [node_handle], now)
        if host.received != [payload2]:
            logger.error("loopback node->host failed")
            return 1

        logger.info(
            "LOOPBACK PASS: host->node len=%d, node->host len=%d, "
            "window=%d, simulated_time=%d ms",
            len(payload1), len(payload2), args.window, now,
        )
        return 0
    except Exception as exc:
        logger.error("loopback failed: %s", exc)
        return 1


# ---------------------------------------------------------------------------
# CLI
# ---------------------------------------------------------------------------

def parse_hex_payload(text):
    if text is None:
        return None
    cleaned = re.sub(r"[\s:_-]", "", text.strip())
    if cleaned.lower().startswith("0x"):
        cleaned = cleaned[2:]
    if not cleaned:
        raise argparse.ArgumentTypeError("empty hex payload")
    if len(cleaned) % 2:
        raise argparse.ArgumentTypeError("hex payload must have even length")
    try:
        payload = bytes.fromhex(cleaned)
    except ValueError:
        raise argparse.ArgumentTypeError("invalid hex payload")
    if not 1 <= len(payload) <= proto.MAX_PAYLOAD:
        raise argparse.ArgumentTypeError(
            "payload length must be in 1..%d" % proto.MAX_PAYLOAD
        )
    return payload


def positive_int(value):
    try:
        result = int(value)
    except ValueError:
        raise argparse.ArgumentTypeError("must be an integer")
    if result <= 0:
        raise argparse.ArgumentTypeError("must be positive")
    return result


def build_parser():
    parser = argparse.ArgumentParser(
        description="ECL-CAN v0.1 PC node simulator",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog=(
            "LC USB-CAN over USB CDC (CAN_LIN_Tool V5.0 analyzer):\n"
            "  %(prog)s --transport lc-serial --port COM16 --node 1 --session 0\n"
            "  %(prog)s --transport lc-serial --port COM16 --send-hex 0102030405\n"
            "\n"
            "other adapters through python-can:\n"
            "  %(prog)s --transport python-can --interface socketcan --channel can0\n"
            "  %(prog)s --transport python-can --interface gs_usb --channel 0 --bitrate 500000\n"
            "  %(prog)s --transport python-can --interface pcan --channel PCAN_USBBUS1 --bitrate 500000\n"
            "\noffline self-test:\n"
            "  %(prog)s --transport loopback --loopback-length 300\n"
        ),
    )
    parser.add_argument("--node", type=int, default=1,
                        help="CAN node id 0..15 (default: 1)")
    parser.add_argument("--session", type=int, default=0,
                        help="session id 0..7 (default: 0)")
    parser.add_argument("--window", type=int, default=proto.DEFAULT_WINDOW,
                        help="receive window 1..8 (default: 4)")
    parser.add_argument("--max-retries", type=int, default=proto.MAX_RETRIES)
    parser.add_argument("--cts-timeout-ms", type=positive_int,
                        default=proto.CTS_TIMEOUT_MS)
    parser.add_argument("--ack-timeout-ms", type=positive_int,
                        default=proto.ACK_TIMEOUT_MS)
    parser.add_argument("--assembly-timeout-ms", type=positive_int,
                        default=proto.ASSEMBLY_TIMEOUT_MS)

    parser.add_argument("--transport",
                        choices=("lc-serial", "python-can", "loopback"),
                        default="lc-serial")
    parser.add_argument("--port", default="COM16",
                        help="LC USB-CAN serial port (default: COM16)")
    parser.add_argument("--baud", type=positive_int, default=9600,
                        help="LC USB CDC serial baud setting (default: 9600)")
    parser.add_argument("--interface", default="socketcan",
                        help="python-can interface (socketcan/gs_usb/slcan/pcan/...)")
    parser.add_argument("--channel", default="can0",
                        help="python-can channel (can0, 0, COM17, PCAN_USBBUS1, ...)")
    parser.add_argument("--bitrate", type=int, default=500000)
    parser.add_argument("--poll-interval-ms", type=positive_int, default=5)
    parser.add_argument("--duration-s", type=float, default=0.0,
                        help="stop after N seconds; 0 means run until Ctrl+C")
    parser.add_argument("--send-hex", type=parse_hex_payload, default=None,
                        help="active node->host payload as HEX")
    parser.add_argument("--send-length", type=positive_int, default=None,
                        help="active node->host payload length with generated bytes")
    parser.add_argument("--send-delay-ms", type=int, default=1000,
                        help="delay before active send (default: 1000 ms)")
    parser.add_argument("--log-frames", action="store_true")

    parser.add_argument("--drop-ack-once", action="store_true")
    parser.add_argument("--drop-cts-once", action="store_true")
    parser.add_argument("--drop-cont-once", action="store_true")
    parser.add_argument("--drop-incoming-ack-once", action="store_true",
                        help="drop the first host ACK seen by a node sender")
    parser.add_argument("--drop-ack-every", type=int, default=0)
    parser.add_argument("--drop-cts-every", type=int, default=0)
    parser.add_argument("--drop-cont-every", type=int, default=0)

    parser.add_argument("--loopback-length", type=positive_int, default=300,
                        help="payload length for the loopback self-test")
    return parser


def main(argv=None):
    parser = build_parser()
    args = parser.parse_args(argv)

    logging.basicConfig(
        level=logging.INFO,
        format="%(asctime)s %(levelname)-5s %(message)s",
    )
    logger = logging.getLogger("can_node_sim")

    try:
        proto.can_id(args.node, args.session, proto.NODE_TO_HOST)
    except ValueError as exc:
        parser.error(str(exc))
    if not 1 <= args.window <= 8:
        parser.error("window must be in 1..8")
    if args.max_retries < 0:
        parser.error("max-retries must be >= 0")
    if args.send_delay_ms < 0:
        parser.error("send-delay-ms must be >= 0")
    if args.send_hex is not None and args.send_length is not None:
        parser.error("--send-hex and --send-length cannot be used together")
    if args.send_length is not None:
        if args.send_length > proto.MAX_PAYLOAD:
            parser.error("send-length must be <= %d" % proto.MAX_PAYLOAD)
        args.send_hex = make_payload(args.send_length, 17)
    if args.loopback_length > proto.MAX_PAYLOAD:
        parser.error("loopback-length must be <= %d" % proto.MAX_PAYLOAD)
    for value, name in (
        (args.drop_ack_every, "drop-ack-every"),
        (args.drop_cts_every, "drop-cts-every"),
        (args.drop_cont_every, "drop-cont-every"),
    ):
        if value < 0:
            parser.error("%s must be >= 0" % name)

    if args.transport == "loopback":
        return run_loopback(args, logger)
    if args.transport == "lc-serial":
        return run_lc_serial(args, logger)
    return run_python_can(args, logger)


if __name__ == "__main__":
    sys.exit(main())
