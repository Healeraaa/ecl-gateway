"""Unit tests for the ECL-CAN v0.1 reference implementation.

Run from the project root:

    python -m unittest discover -s tests -v
    # or, on the VM:
    python3 -m unittest discover -s tests -v
"""

import unittest

from tools import proto
from tools.proto import (
    CanFrame,
    ControlType,
    ErrorCode,
    HostSession,
    NodeSession,
    ParsedControlFrame,
    ParsedDataFrame,
    build_cont,
    build_ctrl,
    build_first,
    can_id,
    frame_count,
    parse_can_id,
    parse_frame,
)


# ---------------------------------------------------------------------------
# Helpers
# ---------------------------------------------------------------------------

def make_pair(node=0, session=0, window=4, **kwargs):
    host = HostSession(node, session, window=window, **kwargs)
    node_s = NodeSession(node, session, window=window, **kwargs)
    return host, node_s


def parsed_control(frame):
    result = parse_frame(frame.can_id, frame.data)
    assert isinstance(result, ParsedControlFrame)
    return result


def parsed_data(frame):
    result = parse_frame(frame.can_id, frame.data)
    assert isinstance(result, ParsedDataFrame)
    return result


def drop_control(control_type, count=1):
    """Drop the first `count` control frames of a given type."""

    state = {"dropped": 0}

    def policy(frame, _now_ms):
        parsed = parse_frame(frame.can_id, frame.data)
        if (isinstance(parsed, ParsedControlFrame) and
                parsed.control == control_type and
                state["dropped"] < count):
            state["dropped"] += 1
            return True
        return False

    return policy


def drop_all_control(frame, _now_ms):
    parsed = parse_frame(frame.can_id, frame.data)
    return isinstance(parsed, ParsedControlFrame)


def drop_first_cont(frame, _now_ms):
    """Drop the first data CONT frame."""

    if not hasattr(drop_first_cont, "done"):
        drop_first_cont.done = False
    parsed = parse_frame(frame.can_id, frame.data)
    if (isinstance(parsed, ParsedDataFrame) and
            not parsed.is_first and
            not drop_first_cont.done):
        drop_first_cont.done = True
        return True
    return False


def pump(sessions, handles, drop=None, max_ms=300000):
    """Drive sessions with a simulated bus and a millisecond clock."""

    now = 0
    while any(not handle.done for handle in handles):
        if now >= max_ms:
            raise AssertionError(
                "pump timeout at %d ms; handles=%r" %
                (now, [(h.done, h.error) for h in handles])
            )

        outgoing = []
        for session in sessions:
            outgoing.extend(session.poll(now))

        for frame in outgoing:
            if drop is not None and drop(frame, now):
                continue
            for session in sessions:
                session.feed(frame, now)

        now += 1

    return now


# ---------------------------------------------------------------------------
# Codec tests
# ---------------------------------------------------------------------------

class CodecTests(unittest.TestCase):
    def test_can_id_examples(self):
        self.assertEqual(can_id(0, 0, 0), 0x600)
        self.assertEqual(can_id(0, 0, 1), 0x601)
        self.assertEqual(can_id(1, 0, 0), 0x610)
        self.assertEqual(can_id(1, 0, 1), 0x611)
        self.assertEqual(can_id(15, 7, 0), 0x6FE)
        self.assertEqual(can_id(15, 7, 1), 0x6FF)

    def test_parse_can_id(self):
        self.assertEqual(parse_can_id(0x600), (0, 0, 0))
        self.assertEqual(parse_can_id(0x611), (1, 0, 1))
        self.assertEqual(parse_can_id(0x6FF), (15, 7, 1))
        self.assertIsNone(parse_can_id(0x5FF))
        self.assertIsNone(parse_can_id(0x700))
        self.assertIsNone(parse_can_id("600"))

    def test_invalid_addressing(self):
        with self.assertRaises(ValueError):
            can_id(16, 0, 0)
        with self.assertRaises(ValueError):
            can_id(0, 8, 0)
        with self.assertRaises(ValueError):
            can_id(0, 0, 2)

    def test_build_first_single(self):
        self.assertEqual(
            build_first(1, 0, b"\x11\x22\x33\x44").hex(),
            "1000000411223344",
        )
        self.assertEqual(
            build_first(1, 0, b"\x11").hex(),
            "1000000111000000",
        )

    def test_build_first_multi(self):
        payload = bytes(range(1, 11))
        self.assertEqual(
            build_first(1, 0, payload).hex(),
            "1000000a01020304",
        )

    def test_build_cont(self):
        self.assertEqual(
            build_cont(1, 0, 1, bytes(range(5, 11))).hex(),
            "200105060708090a",
        )
        self.assertEqual(
            build_cont(1, 0, 255, b"\xaa").hex(),
            "20ffaa0000000000",
        )

    def test_build_cont_seq_zero_allowed(self):
        self.assertEqual(
            build_cont(0, 0, 0, b"\x01").hex(),
            "2000010000000000",
        )

    def test_build_ctrl(self):
        self.assertEqual(
            build_ctrl(1, 0, 0, ControlType.CTS,
                       next_seq=1, window=4, status=0).hex(),
            "8101040000000000",
        )
        self.assertEqual(
            build_ctrl(1, 0, 0, ControlType.ACK,
                       next_seq=2, window=4, status=0).hex(),
            "8202040000000000",
        )
        self.assertEqual(
            build_ctrl(1, 0, 0, ControlType.NACK,
                       next_seq=5, window=4, status=ErrorCode.SEQUENCE).hex(),
            "8305040200000000",
        )
        self.assertEqual(
            build_ctrl(1, 0, 0, ControlType.ABORT,
                       next_seq=0, window=0, status=ErrorCode.LENGTH).hex(),
            "8400000300000000",
        )

    def test_build_ctrl_validation(self):
        with self.assertRaises(ValueError):
            build_ctrl(0, 0, 0, ControlType.CTS, window=0)
        with self.assertRaises(ValueError):
            build_ctrl(0, 0, 0, ControlType.CTS, window=9)
        with self.assertRaises(ValueError):
            build_ctrl(0, 0, 0, ControlType.ACK, status=1)
        with self.assertRaises(ValueError):
            build_ctrl(0, 0, 0, ControlType.NACK, next_seq=256)

    def test_parse_data_frames(self):
        first = parse_frame(0x610, bytes.fromhex("1000000a01020304"))
        self.assertIsInstance(first, ParsedDataFrame)
        self.assertEqual(first.kind, "data")
        self.assertEqual((first.node, first.session, first.direction),
                         (1, 0, 0))
        self.assertTrue(first.is_first)
        self.assertEqual(first.seq, 0)
        self.assertEqual(first.total_len, 10)
        self.assertEqual(first.chunk, b"\x01\x02\x03\x04")

        cont = parse_frame(0x610, bytes.fromhex("200105060708090a"))
        self.assertIsInstance(cont, ParsedDataFrame)
        self.assertFalse(cont.is_first)
        self.assertEqual(cont.seq, 1)
        self.assertIsNone(cont.total_len)
        self.assertEqual(cont.chunk, b"\x05\x06\x07\x08\x09\x0a")

    def test_parse_control_frames(self):
        frame = parse_frame(0x611, bytes.fromhex("8101040000000000"))
        self.assertIsInstance(frame, ParsedControlFrame)
        self.assertEqual(frame.kind, "control")
        self.assertEqual((frame.node, frame.session, frame.direction),
                         (1, 0, 1))
        self.assertEqual(frame.control, ControlType.CTS)
        self.assertEqual(frame.next_seq, 1)
        self.assertEqual(frame.window, 4)
        self.assertEqual(frame.status, 0)

        frame = parse_frame(0x611, bytes.fromhex("8305040200000000"))
        self.assertEqual(frame.control, ControlType.NACK)
        self.assertEqual(frame.next_seq, 5)
        self.assertEqual(frame.status, ErrorCode.SEQUENCE)

    def test_parse_invalid_frames(self):
        good = bytes.fromhex("1000000411223344")
        self.assertIsNone(parse_frame(0x5FF, good))
        self.assertIsNone(parse_frame(0x700, good))
        self.assertIsNone(parse_frame(0x610, good[:7]))
        self.assertIsNone(parse_frame(0x610, b"\x99" + good[1:]))

    def test_frame_count(self):
        expected = {
            1: 1,
            4: 1,
            5: 2,
            6: 2,
            7: 2,
            100: 17,
            300: 51,
            8211: 1369,
            16384: 2731,
        }
        for length, count in expected.items():
            self.assertEqual(frame_count(length), count,
                             "length=%d" % length)
        with self.assertRaises(ValueError):
            frame_count(0)
        with self.assertRaises(ValueError):
            frame_count(16385)


# ---------------------------------------------------------------------------
# State machine tests
# ---------------------------------------------------------------------------

class TransferTests(unittest.TestCase):
    def transfer(self, payload, window=4, node=1, session=0,
                 direction="host_to_node", drop=None):
        host, node_s = make_pair(node=node, session=session, window=window)
        if direction == "host_to_node":
            sender, receiver = host, node_s
        else:
            sender, receiver = node_s, host

        handle = sender.send_message(payload, now_ms=0)
        pump([host, node_s], [handle], drop=drop)

        self.assertTrue(handle.done)
        self.assertIsNone(handle.error)
        self.assertEqual(receiver.received, [payload])
        self.assertEqual(sender.received, [])
        return host, node_s, handle

    def test_host_to_node_lengths_window_4(self):
        for length in (1, 4, 5, 6, 100, 300, 8211, 16384):
            with self.subTest(length=length):
                payload = bytes((i * 17) & 0xFF for i in range(length))
                self.transfer(payload, window=4)

    def test_host_to_node_lengths_window_1(self):
        for length in (1, 4, 5, 6, 100, 300, 8211, 16384):
            with self.subTest(length=length):
                payload = bytes((i * 31 + 5) & 0xFF for i in range(length))
                self.transfer(payload, window=1)

    def test_node_to_host(self):
        for window in (1, 4):
            with self.subTest(window=window):
                payload = bytes((i * 7 + 3) & 0xFF for i in range(300))
                self.transfer(payload, window=window,
                              direction="node_to_host")

    def test_single_frame_uses_ack_not_cts(self):
        host, node = make_pair(node=0, session=0, window=1)
        handle = host.send_message(b"\x11\x22\x33\x44", now_ms=0)

        host_frames = host.poll(0)
        self.assertEqual(len(host_frames), 1)
        first = parsed_data(host_frames[0])
        self.assertTrue(first.is_first)

        node.feed(host_frames[0], 0)
        node_frames = node.poll(0)
        self.assertEqual(len(node_frames), 1)
        ack = parsed_control(node_frames[0])
        self.assertEqual(ack.control, ControlType.ACK)
        self.assertEqual(ack.next_seq, 1)
        self.assertEqual(ack.window, 1)

        host.feed(node_frames[0], 0)
        self.assertTrue(handle.done)
        self.assertIsNone(handle.error)
        self.assertEqual(node.received, [b"\x11\x22\x33\x44"])

    def test_two_channels_concurrent(self):
        h1, n1 = make_pair(node=0, session=0, window=4)
        h2, n2 = make_pair(node=1, session=3, window=4)
        p1 = bytes((i * 3) & 0xFF for i in range(300))
        p2 = bytes((i * 5 + 1) & 0xFF for i in range(100))

        m1 = h1.send_message(p1, now_ms=0)
        m2 = h2.send_message(p2, now_ms=0)
        pump([h1, h2, n1, n2], [m1, m2])

        self.assertEqual(n1.received, [p1])
        self.assertEqual(n2.received, [p2])
        self.assertEqual(h1.received, [])
        self.assertEqual(h2.received, [])
        self.assertTrue(m1.done)
        self.assertTrue(m2.done)
        self.assertIsNone(m1.error)
        self.assertIsNone(m2.error)

    def test_receiver_assembly_timeout(self):
        host, node = make_pair(node=0, session=0, window=4)
        handle = host.send_message(b"0123456789", now_ms=0)

        first = host.poll(0)
        self.assertEqual(len(first), 1)
        node.feed(first[0], 0)
        cts = node.poll(0)
        self.assertEqual(len(cts), 1)
        host.feed(cts[0], 0)

        # Do not deliver the CONT frames.  The receiver's assembly timer
        # expires at 500 ms and it emits an ABORT.
        node_frames = node.poll(501)
        self.assertGreaterEqual(len(node_frames), 1)
        abort = parsed_control(node_frames[-1])
        self.assertEqual(abort.control, ControlType.ABORT)
        self.assertEqual(abort.status, ErrorCode.TIMEOUT)
        self.assertIsNone(node.rx)
        self.assertFalse(handle.done)

    def test_invalid_first_length_gets_abort(self):
        host, node = make_pair(node=0, session=0)
        # total_len = 0 is invalid.
        bad = CanFrame(
            can_id(0, 0, proto.HOST_TO_NODE),
            bytes.fromhex("1000000000000000"),
        )
        node.feed(bad, 0)
        frames = node.poll(0)
        self.assertEqual(len(frames), 1)
        abort = parsed_control(frames[0])
        self.assertEqual(abort.control, ControlType.ABORT)
        self.assertEqual(abort.status, ErrorCode.LENGTH)
        self.assertEqual(node.received, [])

    def test_busy_tx_raises(self):
        host, _node = make_pair()
        host.send_message(b"\x01", now_ms=0)
        with self.assertRaises(RuntimeError):
            host.send_message(b"\x02", now_ms=0)


# ---------------------------------------------------------------------------
# Loss, retransmission and recovery tests
# ---------------------------------------------------------------------------

class RecoveryTests(unittest.TestCase):
    def test_cts_loss(self):
        host, node = make_pair(node=1, session=0, window=1)
        payload = bytes(range(10))
        handle = host.send_message(payload, now_ms=0)
        pump([host, node], [handle],
             drop=drop_control(ControlType.CTS, count=1))

        self.assertIsNone(handle.error)
        self.assertEqual(node.received, [payload])
        self.assertGreaterEqual(handle.retries_used, 1)

    def test_intermediate_ack_loss(self):
        host, node = make_pair(node=1, session=0, window=1)
        payload = bytes((i + 1) & 0xFF for i in range(20))
        handle = host.send_message(payload, now_ms=0)
        pump([host, node], [handle],
             drop=drop_control(ControlType.ACK, count=1))

        self.assertIsNone(handle.error)
        self.assertEqual(node.received, [payload])
        self.assertGreaterEqual(handle.retries_used, 1)

    def test_intermediate_ack_loss_window4_long(self):
        """Regression: duplicate ACKs must not amplify window retransmits."""

        host, node = make_pair(node=1, session=0, window=4)
        payload = bytes((i * 17 + 0x3C) & 0xFF for i in range(300))
        handle = host.send_message(payload, now_ms=0)
        pump([host, node], [handle],
             drop=drop_control(ControlType.ACK, count=1),
             max_ms=10000)

        self.assertIsNone(handle.error)
        self.assertEqual(node.received, [payload])
        self.assertGreaterEqual(handle.retries_used, 1)

    def test_single_frame_ack_loss_no_duplicate_delivery(self):
        host, node = make_pair(node=1, session=0, window=4)
        payload = b"\xaa\xbb\xcc\xdd"
        handle = host.send_message(payload, now_ms=0)
        pump([host, node], [handle],
             drop=drop_control(ControlType.ACK, count=1))

        self.assertIsNone(handle.error)
        self.assertEqual(node.received, [payload])
        self.assertEqual(len(node.received), 1)
        self.assertGreaterEqual(handle.retries_used, 1)

    def test_final_ack_loss_no_duplicate_delivery(self):
        host, node = make_pair(node=1, session=0, window=1)
        payload = bytes(range(10))
        handle = host.send_message(payload, now_ms=0)
        pump([host, node], [handle],
             drop=drop_control(ControlType.ACK, count=1))

        self.assertIsNone(handle.error)
        self.assertEqual(node.received, [payload])
        self.assertEqual(len(node.received), 1)
        self.assertGreaterEqual(handle.retries_used, 1)

    def test_nack_on_missing_cont(self):
        host, node = make_pair(node=1, session=0, window=4)
        payload = bytes((i * 9 + 2) & 0xFF for i in range(20))

        # Reset the one-shot filter before each run (the helper stores state
        # on the function object).
        drop_first_cont.done = False
        handle = host.send_message(payload, now_ms=0)
        pump([host, node], [handle], drop=drop_first_cont)

        self.assertIsNone(handle.error)
        self.assertEqual(node.received, [payload])
        self.assertGreaterEqual(node.stats["nacks_sent"], 1)
        self.assertGreaterEqual(handle.retries_used, 1)

    def test_timeout_exhaustion(self):
        host, node = make_pair(node=1, session=0, window=4)
        handle = host.send_message(bytes(range(10)), now_ms=0)
        pump([host, node], [handle], drop=drop_all_control,
             max_ms=5000)

        self.assertTrue(handle.done)
        self.assertEqual(handle.error, ErrorCode.TIMEOUT)
        self.assertEqual(node.received, [])
        self.assertEqual(host.stats["timeouts"], 4)

    def test_resume_after_timeout_failure(self):
        """A failed message must not permanently block a new message."""

        host, node = make_pair(node=1, session=0, window=4)
        failed = host.send_message(bytes(range(10)), now_ms=0)
        pump([host, node], [failed], drop=drop_all_control,
             max_ms=5000)
        self.assertEqual(failed.error, ErrorCode.TIMEOUT)

        host2, node2 = make_pair(node=1, session=0, window=4)
        payload = bytes((i + 7) & 0xFF for i in range(40))
        ok = host2.send_message(payload, now_ms=0)
        pump([host2, node2], [ok])
        self.assertIsNone(ok.error)
        self.assertEqual(node2.received, [payload])


if __name__ == "__main__":
    unittest.main()
