"""Tests for the PC node simulator core.

These tests use an in-process HostSession as a mock host and do not require
python-can or CAN hardware.
"""

import hashlib
import logging
import unittest
import zlib

from tools import proto
from tools.can_node_sim import (
    DropPolicy,
    LcStreamParser,
    NodeSimulator,
    decode_lc_can_frame,
    encode_lc_can_frame,
)


_LOG = logging.getLogger("test_can_node_sim")
_LOG.addHandler(logging.NullHandler())
_LOG.setLevel(logging.CRITICAL)


def make_pair(drop_policy=None, active_payload=None, active_delay_ms=0):
    host = proto.HostSession(1, 0, window=4)
    sim = NodeSimulator(
        node=1,
        session=0,
        window=4,
        drop_policy=drop_policy,
        active_payload=active_payload,
        active_delay_ms=active_delay_ms,
        logger=_LOG,
    )
    return host, sim


def pump(host, sim, handles=(), predicate=None, max_ms=100000):
    now = 0
    while True:
        if not handles and predicate is not None and predicate():
            return now
        if handles and all(handle.done for handle in handles):
            return now
        if now >= max_ms:
            raise AssertionError("simulator pump timeout at %d ms" % now)

        host_frames = host.poll(now)
        sim_frames = sim.poll(now)
        for frame in host_frames:
            sim.feed(frame, now)
        for frame in sim_frames:
            host.feed(frame, now)
        now += 1


class NodeSimulatorTests(unittest.TestCase):
    def test_host_to_node_and_metadata(self):
        host, sim = make_pair()
        payload = bytes((i * 3 + 1) & 0xFF for i in range(100))
        handle = host.send_message(payload, 0)
        pump(host, sim, handles=[handle])

        self.assertIsNone(handle.error)
        self.assertEqual(len(sim.rx_records), 1)
        record = sim.rx_records[0]
        self.assertEqual(record.direction, "host->node")
        self.assertEqual(record.payload, payload)
        self.assertEqual(record.length, len(payload))
        self.assertEqual(record.sha256,
                         hashlib.sha256(payload).hexdigest())
        self.assertEqual(record.crc32, zlib.crc32(payload) & 0xFFFFFFFF)
        self.assertGreaterEqual(record.elapsed_ms, 0)

    def test_node_active_send(self):
        payload = bytes((i * 7 + 2) & 0xFF for i in range(80))
        host, sim = make_pair(active_payload=payload, active_delay_ms=0)
        pump(host, sim, predicate=lambda: bool(sim.tx_records) and
             bool(host.received))

        self.assertEqual(host.received, [payload])
        self.assertEqual(len(sim.tx_records), 1)
        record = sim.tx_records[0]
        self.assertEqual(record.direction, "node->host")
        self.assertEqual(record.payload, payload)
        self.assertEqual(record.sha256,
                         hashlib.sha256(payload).hexdigest())

    def test_node_active_send_incoming_ack_loss_recovers(self):
        drop = DropPolicy(
            node=1, session=0, recv_direction=proto.HOST_TO_NODE,
            drop_incoming_ack_once=True, logger=_LOG,
        )
        payload = bytes((i * 11 + 5) & 0xFF for i in range(100))
        host, sim = make_pair(
            drop_policy=drop, active_payload=payload, active_delay_ms=0,
        )
        pump(host, sim, predicate=lambda: bool(sim.tx_records) and
             bool(host.received))

        self.assertEqual(host.received, [payload])
        self.assertEqual(len(sim.tx_records), 1)
        self.assertEqual(sim.tx_records[0].payload, payload)

    def test_drop_ack_once_recovers(self):
        drop = DropPolicy(
            node=1, session=0, recv_direction=proto.HOST_TO_NODE,
            drop_ack_once=True, logger=_LOG,
        )
        host, sim = make_pair(drop_policy=drop)
        payload = bytes((i * 17 + 0x3C) & 0xFF for i in range(300))
        handle = host.send_message(payload, 0)
        pump(host, sim, handles=[handle], max_ms=10000)

        self.assertIsNone(handle.error)
        self.assertEqual(sim.rx_records[-1].payload, payload)
        self.assertGreaterEqual(handle.retries_used, 1)

    def test_drop_cts_once_recovers(self):
        drop = DropPolicy(
            node=1, session=0, recv_direction=proto.HOST_TO_NODE,
            drop_cts_once=True, logger=_LOG,
        )
        host, sim = make_pair(drop_policy=drop)
        payload = bytes((i * 19 + 3) & 0xFF for i in range(100))
        handle = host.send_message(payload, 0)
        pump(host, sim, handles=[handle], max_ms=10000)

        self.assertIsNone(handle.error)
        self.assertEqual(sim.rx_records[-1].payload, payload)
        self.assertGreaterEqual(handle.retries_used, 1)

    def test_drop_cont_once_recovers(self):
        drop = DropPolicy(
            node=1, session=0, recv_direction=proto.HOST_TO_NODE,
            drop_cont_once=True, logger=_LOG,
        )
        host, sim = make_pair(drop_policy=drop)
        payload = bytes((i * 23 + 5) & 0xFF for i in range(100))
        handle = host.send_message(payload, 0)
        pump(host, sim, handles=[handle], max_ms=10000)

        self.assertIsNone(handle.error)
        self.assertEqual(sim.rx_records[-1].payload, payload)
        self.assertGreaterEqual(handle.retries_used, 1)


class LcProtocolTests(unittest.TestCase):
    def test_encode_standard_can_frame(self):
        frame = proto.CanFrame(
            0x123, bytes.fromhex("1122334455667788")
        )
        self.assertEqual(
            encode_lc_can_frame(frame).hex(),
            "0123010000000000000000081122334455667788",
        )

    def test_decode_frame_received_from_board(self):
        # Captured from CAN_LIN_Tool V5.0 / COM16 while the board sent
        # cansend can0 124#A1B2C3D4E5F60708.
        raw = bytes.fromhex(
            "0124010000F9FFFFFF000008A1B2C3D4E5F60708"
        )
        frame = decode_lc_can_frame(raw)
        self.assertEqual(frame, proto.CanFrame(
            0x124, bytes.fromhex("A1B2C3D4E5F60708")
        ))

    def test_reject_non_can_frame(self):
        raw = bytearray.fromhex(
            "0124010000F9FFFFFF000008A1B2C3D4E5F60708"
        )
        self.assertIsNone(decode_lc_can_frame(raw[:19]))
        bad = bytearray(raw)
        bad[0] = 0x02
        self.assertIsNone(decode_lc_can_frame(bad))
        bad = bytearray(raw)
        bad[9] = 1
        self.assertIsNone(decode_lc_can_frame(bad))

    def test_stream_parser_reassembles_and_resyncs(self):
        first = encode_lc_can_frame(
            proto.CanFrame(0x123, bytes.fromhex("1122334455667788"))
        )
        second = encode_lc_can_frame(
            proto.CanFrame(0x124, bytes.fromhex("A1B2C3D4E5F60708"))
        )
        parser = LcStreamParser()
        self.assertEqual(parser.feed(b"\x00\x55" + first[:10]), [])
        frames = parser.feed(first[10:] + second[:5])
        self.assertEqual(len(frames), 1)
        self.assertEqual(frames[0].can_id, 0x123)
        frames = parser.feed(second[5:])
        self.assertEqual(len(frames), 1)
        self.assertEqual(frames[0].can_id, 0x124)
        self.assertEqual(frames[0].data,
                         bytes.fromhex("A1B2C3D4E5F60708"))


if __name__ == "__main__":
    unittest.main()
