"""ECL-CAN v0.1 protocol reference implementation.

This module is pure Python (standard library only) and has no hardware
dependency.  It is intentionally written for Python 3.6+ so it can run on the
Ubuntu 18.04 build VM as well as on newer Python versions.

It implements:

* CAN ID allocation and parsing;
* FIRST/CONT data frame builders;
* CTS/ACK/NACK/ABORT control frame builders;
* parse_frame() for data and control frames;
* event-driven HostSession and NodeSession state machines;
* window flow control, timeout/retry, single-frame ACK, duplicate handling.

The state machines are deterministic and clock-injected: the caller passes
now_ms into send_message(), feed() and poll(), and takes outgoing frames from
poll().  This makes them usable both for unit tests with a mock bus and for a
later PC-side CAN simulator.
"""

from enum import IntEnum
from typing import List, NamedTuple, Optional, Union


# ---------------------------------------------------------------------------
# Protocol constants (ECL-CAN v0.1)
# ---------------------------------------------------------------------------

BASE_ID = 0x600
MAX_NODES = 16
MAX_SESSIONS = 8
MAX_PAYLOAD = 16384

DEFAULT_WINDOW = 4
CTS_TIMEOUT_MS = 100
ACK_TIMEOUT_MS = 100
MAX_RETRIES = 3
ASSEMBLY_TIMEOUT_MS = 500
COMPLETED_CACHE_MS = 1000

FLAG_FIRST = 0x10
FLAG_CONT = 0x20

HOST_TO_NODE = 0
NODE_TO_HOST = 1


class ControlType(IntEnum):
    CTS = 0x81
    ACK = 0x82
    NACK = 0x83
    ABORT = 0x84


class ErrorCode(IntEnum):
    OK = 0
    TIMEOUT = 1
    SEQUENCE = 2
    LENGTH = 3
    BUSY = 4
    ABORTED = 5
    NOT_READY = 6


class Role(IntEnum):
    HOST = 0
    NODE = 1


class TxState(IntEnum):
    IDLE = 0
    WAIT_CTS = 1
    WAIT_ACK = 2
    DONE = 3
    ERROR = 4


# ---------------------------------------------------------------------------
# Data structures
# ---------------------------------------------------------------------------

class CanFrame(NamedTuple):
    """One classic CAN frame: 11-bit identifier plus 8 data bytes."""

    can_id: int
    data: bytes


class ParsedDataFrame(NamedTuple):
    can_id: int
    node: int
    session: int
    direction: int
    is_first: bool
    seq: int
    total_len: Optional[int]
    chunk: bytes

    @property
    def kind(self):
        return "data"


class ParsedControlFrame(NamedTuple):
    can_id: int
    node: int
    session: int
    direction: int
    control: ControlType
    next_seq: int
    window: int
    status: int

    @property
    def kind(self):
        return "control"


ParsedFrame = Union[ParsedDataFrame, ParsedControlFrame]


# ---------------------------------------------------------------------------
# Channel / CAN ID helpers
# ---------------------------------------------------------------------------

def _check_node_session(node, session):
    if not isinstance(node, int) or not 0 <= node < MAX_NODES:
        raise ValueError("node must be an integer in 0..15")
    if not isinstance(session, int) or not 0 <= session < MAX_SESSIONS:
        raise ValueError("session must be an integer in 0..7")


def _check_direction(direction):
    if direction not in (HOST_TO_NODE, NODE_TO_HOST):
        raise ValueError("direction must be 0 (host->node) or 1 (node->host)")


def can_id(node, session, direction):
    """Build the 11-bit standard CAN ID for a node/session/direction."""

    _check_node_session(node, session)
    _check_direction(direction)
    return BASE_ID + (node << 4) + (session << 1) + direction


def parse_can_id(value):
    """Parse a CAN ID into (node, session, direction), or None."""

    if not isinstance(value, int):
        return None
    if value < BASE_ID or value > 0x6FF:
        return None
    offset = value - BASE_ID
    node = offset >> 4
    session = (offset >> 1) & 0x07
    direction = offset & 0x01
    return node, session, direction


# ---------------------------------------------------------------------------
# Frame builders
# ---------------------------------------------------------------------------

def frame_count(total_len):
    """Return the number of data frames for a message length."""

    if not isinstance(total_len, int) or not 1 <= total_len <= MAX_PAYLOAD:
        raise ValueError("total_len must be in 1..%d" % MAX_PAYLOAD)
    if total_len <= 4:
        return 1
    return 1 + (total_len - 4 + 5) // 6


def build_first(node, session, payload):
    """Build the 8-byte FIRST frame data for the full payload.

    The first 4 payload bytes are carried in bytes 4..7.  Unused trailing
    bytes are padded with zero.
    """

    _check_node_session(node, session)
    data = bytes(payload)
    if not 1 <= len(data) <= MAX_PAYLOAD:
        raise ValueError("payload length must be in 1..%d" % MAX_PAYLOAD)

    total = len(data).to_bytes(2, "big")
    chunk = data[:4].ljust(4, b"\x00")
    return bytes([FLAG_FIRST, 0x00]) + total + chunk


def build_cont(node, session, seq, chunk):
    """Build one 8-byte CONT frame data for a payload chunk (1..6 bytes)."""

    _check_node_session(node, session)
    if not isinstance(seq, int) or not 0 <= seq <= 0xFF:
        raise ValueError("seq must be in 0..255")
    data = bytes(chunk)
    if not 1 <= len(data) <= 6:
        raise ValueError("CONT chunk length must be in 1..6")
    return bytes([FLAG_CONT, seq]) + data.ljust(6, b"\x00")


def _check_status(status):
    if not isinstance(status, int) or not 0 <= status <= 0xFF:
        raise ValueError("status/error must be in 0..255")


def build_ctrl(node, session, direction, ctrl, next_seq=0,
               window=DEFAULT_WINDOW, status=0):
    """Build an 8-byte control frame data.

    For CTS/ACK status must be 0.  For NACK status is the error code.  For
    ABORT, next_seq and window are forced to 0 and status is the reason code.
    The CAN ID is derived separately with can_id(node, session, direction).
    """

    _check_node_session(node, session)
    _check_direction(direction)
    control = ControlType(ctrl)
    _check_status(status)

    if control == ControlType.ABORT:
        next_seq = 0
        window = 0
    else:
        if not isinstance(next_seq, int) or not 0 <= next_seq <= 0xFF:
            raise ValueError("next_seq must be in 0..255")
        if not isinstance(window, int) or not 1 <= window <= 8:
            raise ValueError("window must be in 1..8")
        if control in (ControlType.CTS, ControlType.ACK) and status != 0:
            raise ValueError("CTS/ACK status must be 0 in ECL-CAN v0.1")

    data = bytearray(8)
    data[0] = int(control)
    data[1] = next_seq & 0xFF
    data[2] = window & 0xFF
    data[3] = status & 0xFF
    return bytes(data)


def parse_frame(can_id, data):
    """Parse one CAN frame.

    Returns ParsedDataFrame, ParsedControlFrame, or None when the CAN ID,
    DLC, or frame type is invalid.
    """

    info = parse_can_id(can_id)
    if info is None:
        return None
    if not isinstance(data, (bytes, bytearray, memoryview)):
        return None
    raw = bytes(data)
    if len(raw) != 8:
        return None

    node, session, direction = info
    flag = raw[0]

    if flag == FLAG_FIRST:
        total_len = (raw[2] << 8) | raw[3]
        return ParsedDataFrame(
            can_id=can_id,
            node=node,
            session=session,
            direction=direction,
            is_first=True,
            seq=raw[1],
            total_len=total_len,
            chunk=raw[4:8],
        )

    if flag == FLAG_CONT:
        return ParsedDataFrame(
            can_id=can_id,
            node=node,
            session=session,
            direction=direction,
            is_first=False,
            seq=raw[1],
            total_len=None,
            chunk=raw[2:8],
        )

    try:
        control = ControlType(flag)
    except ValueError:
        return None

    return ParsedControlFrame(
        can_id=can_id,
        node=node,
        session=session,
        direction=direction,
        control=control,
        next_seq=raw[1],
        window=raw[2],
        status=raw[3],
    )


# ---------------------------------------------------------------------------
# State machine objects
# ---------------------------------------------------------------------------

class TxMessage(object):
    """Handle returned by Session.send_message()."""

    __slots__ = (
        "payload",
        "total_len",
        "total_frames",
        "window",
        "state",
        "last_acked_index",
        "next_send_index",
        "retries_used",
        "deadline_ms",
        "done",
        "error",
    )

    def __init__(self, payload, total_frames, window):
        self.payload = payload
        self.total_len = len(payload)
        self.total_frames = total_frames
        self.window = window
        self.state = TxState.IDLE
        self.last_acked_index = 0
        self.next_send_index = 0
        self.retries_used = 0
        self.deadline_ms = 0
        self.done = False
        self.error = None


class _RxAssembly(object):
    __slots__ = (
        "total_len",
        "total_frames",
        "window",
        "payload",
        "next_expected_index",
        "received_since_ack",
        "deadline_ms",
    )

    def __init__(self, total_len, total_frames, window, payload):
        self.total_len = total_len
        self.total_frames = total_frames
        self.window = window
        self.payload = payload
        self.next_expected_index = 1
        self.received_since_ack = 0
        self.deadline_ms = 0


class _CompletedMessage(object):
    __slots__ = (
        "total_len",
        "total_frames",
        "window",
        "expires_at_ms",
        "payload",
    )

    def __init__(self, total_len, total_frames, window, expires_at_ms, payload):
        self.total_len = total_len
        self.total_frames = total_frames
        self.window = window
        self.expires_at_ms = expires_at_ms
        self.payload = payload


class Session(object):
    """One endpoint of one ECL-CAN channel.

    A Session is single-threaded and deterministic.  The caller owns the bus
    and the clock: it calls poll(now_ms) for outgoing frames, delivers frames
    to the peer with feed(frame, now_ms), and advances now_ms as needed.
    """

    def __init__(self, role, node, session=0,
                 window=DEFAULT_WINDOW,
                 max_retries=MAX_RETRIES,
                 cts_timeout_ms=CTS_TIMEOUT_MS,
                 ack_timeout_ms=ACK_TIMEOUT_MS,
                 assembly_timeout_ms=ASSEMBLY_TIMEOUT_MS,
                 completed_cache_ms=COMPLETED_CACHE_MS):
        self.role = Role(role)
        _check_node_session(node, session)
        if not isinstance(window, int) or not 1 <= window <= 8:
            raise ValueError("window must be in 1..8")
        if not isinstance(max_retries, int) or max_retries < 0:
            raise ValueError("max_retries must be >= 0")
        if cts_timeout_ms <= 0 or ack_timeout_ms <= 0:
            raise ValueError("timeouts must be positive")
        if assembly_timeout_ms <= 0 or completed_cache_ms <= 0:
            raise ValueError("timeouts/cache must be positive")

        self.node = node
        self.session = session
        self.window = window
        self.max_retries = max_retries
        self.cts_timeout_ms = cts_timeout_ms
        self.ack_timeout_ms = ack_timeout_ms
        self.assembly_timeout_ms = assembly_timeout_ms
        self.completed_cache_ms = completed_cache_ms

        self.send_direction = (
            HOST_TO_NODE if self.role == Role.HOST else NODE_TO_HOST
        )
        self.recv_direction = (
            NODE_TO_HOST if self.role == Role.HOST else HOST_TO_NODE
        )

        self.outbox = []          # List[CanFrame]
        self.received = []        # List[bytes], complete messages in order
        self.tx = None            # Optional[TxMessage]
        self.rx = None            # Optional[_RxAssembly]
        self.completed = None     # Optional[_CompletedMessage]

        self.stats = {
            "tx_messages": 0,
            "rx_messages": 0,
            "tx_frames": 0,
            "rx_frames": 0,
            "tx_control_frames": 0,
            "rx_control_frames": 0,
            "retries": 0,
            "timeouts": 0,
            "nacks_sent": 0,
            "nacks_received": 0,
            "aborts_sent": 0,
            "aborts_received": 0,
            "invalid_frames": 0,
            "ignored_frames": 0,
            "duplicate_frames": 0,
            "assemblies_dropped": 0,
        }

    # -- public API ---------------------------------------------------------

    def send_message(self, payload, now_ms=0):
        """Start one outgoing message and return its TxMessage handle."""

        if self.tx is not None:
            raise RuntimeError("session already has an outstanding TX message")

        data = bytes(payload)
        if not 1 <= len(data) <= MAX_PAYLOAD:
            raise ValueError("payload length must be in 1..%d" % MAX_PAYLOAD)

        total_frames = frame_count(len(data))
        message = TxMessage(data, total_frames, self.window)
        self.tx = message
        self.stats["tx_messages"] += 1
        self._queue_first_frame(message, now_ms)
        return message

    def poll(self, now_ms=0):
        """Handle timeouts and return all frames queued for transmission."""

        self._check_tx_timeout(now_ms)

        if self.rx is not None and now_ms >= self.rx.deadline_ms:
            self._drop_rx()

        if (self.completed is not None and
                now_ms > self.completed.expires_at_ms):
            self.completed = None

        frames = self.outbox
        self.outbox = []
        return frames

    def feed(self, frame, now_ms=0):
        """Process one incoming CAN frame."""

        parsed = parse_frame(frame.can_id, frame.data)
        if parsed is None:
            self.stats["invalid_frames"] += 1
            return

        if (parsed.node != self.node or
                parsed.session != self.session or
                parsed.direction != self.recv_direction):
            self.stats["ignored_frames"] += 1
            return

        if isinstance(parsed, ParsedDataFrame):
            self._handle_data(parsed, now_ms)
        else:
            self._handle_control(parsed, now_ms)

    def pop_received(self):
        """Pop one complete received message, or return None."""

        if not self.received:
            return None
        return self.received.pop(0)

    # -- low-level send helpers --------------------------------------------

    def _queue_data(self, data):
        self.outbox.append(
            CanFrame(can_id(self.node, self.session, self.send_direction),
                     bytes(data))
        )
        self.stats["tx_frames"] += 1

    def _queue_control(self, control, next_seq=0, window=None, status=0):
        if window is None:
            window = self.window
        data = build_ctrl(
            self.node, self.session, self.send_direction, control,
            next_seq=next_seq, window=window, status=status,
        )
        self.outbox.append(
            CanFrame(can_id(self.node, self.session, self.send_direction), data)
        )
        self.stats["tx_control_frames"] += 1
        if control == ControlType.NACK:
            self.stats["nacks_sent"] += 1
        elif control == ControlType.ABORT:
            self.stats["aborts_sent"] += 1

    def _queue_first_frame(self, message, now_ms):
        self._queue_data(build_first(self.node, self.session, message.payload))
        message.next_send_index = 1
        if message.total_frames == 1:
            message.state = TxState.WAIT_ACK
            message.deadline_ms = now_ms + self.ack_timeout_ms
        else:
            message.state = TxState.WAIT_CTS
            message.deadline_ms = now_ms + self.cts_timeout_ms

    def _send_window(self, message, start_index, now_ms):
        if message.total_frames <= 1:
            self._queue_first_frame(message, now_ms)
            return

        if start_index < 1:
            start_index = 1
        end_index = min(start_index + message.window, message.total_frames)

        for index in range(start_index, end_index):
            offset = 4 + (index - 1) * 6
            chunk = message.payload[offset:offset + 6]
            self._queue_data(
                build_cont(self.node, self.session, index & 0xFF, chunk)
            )

        message.last_acked_index = start_index
        message.next_send_index = end_index
        message.state = TxState.WAIT_ACK
        message.deadline_ms = now_ms + self.ack_timeout_ms

    # -- sender state -------------------------------------------------------

    def _fail_tx(self, message, error):
        if message.done:
            return
        message.state = TxState.ERROR
        message.error = error
        message.done = True
        self.tx = None

    def _complete_tx(self, message):
        if message.done:
            return
        message.state = TxState.DONE
        message.error = None
        message.done = True
        self.tx = None

    def _check_tx_timeout(self, now_ms):
        message = self.tx
        if message is None:
            return
        if message.state not in (TxState.WAIT_CTS, TxState.WAIT_ACK):
            return
        if now_ms < message.deadline_ms:
            return

        self.stats["timeouts"] += 1

        if message.retries_used >= self.max_retries:
            self._fail_tx(message, ErrorCode.TIMEOUT)
            return

        message.retries_used += 1
        self.stats["retries"] += 1

        if message.state == TxState.WAIT_CTS:
            self._queue_first_frame(message, now_ms)
        elif message.total_frames == 1:
            self._queue_first_frame(message, now_ms)
        else:
            self._send_window(message, message.last_acked_index, now_ms)

    def _resolve_ack_index(self, message, next_seq, include_start=False):
        """Map a wire next_seq to the frame index inside the current window.

        An ACK/CTS equal to ``last_acked_index`` means "no progress" and must
        be ignored.  NACK may legitimately ask to retransmit the first frame
        of the current window, so it passes include_start=True.
        """

        wanted = next_seq & 0xFF
        start = (message.last_acked_index if include_start
                 else message.last_acked_index + 1)
        for index in range(start, message.next_send_index + 1):
            if (index & 0xFF) == wanted:
                return index
        return None

    # -- receiver state -----------------------------------------------------

    def _drop_rx(self):
        self.rx = None
        self.stats["assemblies_dropped"] += 1
        self._queue_control(ControlType.ABORT,
                            next_seq=0, window=0,
                            status=ErrorCode.TIMEOUT)

    def _is_recent_duplicate(self, seq):
        if self.rx is None:
            return False
        for back in range(1, self.rx.window + 1):
            index = self.rx.next_expected_index - back
            if index >= 1 and (index & 0xFF) == seq:
                return True
        return False

    def _is_completed_duplicate(self, seq):
        completed = self.completed
        if completed is None:
            return False
        start = max(1, completed.total_frames - completed.window)
        for index in range(start, completed.total_frames):
            if (index & 0xFF) == seq:
                return True
        return False

    def _handle_data(self, frame, now_ms):
        if frame.is_first:
            self._handle_first(frame, now_ms)
        else:
            self._handle_cont(frame, now_ms)

    def _handle_first(self, frame, now_ms):
        total_len = frame.total_len
        if total_len is None or not 1 <= total_len <= MAX_PAYLOAD:
            self._queue_control(ControlType.ABORT, next_seq=0, window=0,
                                status=ErrorCode.LENGTH)
            return

        if self.rx is not None:
            if total_len == self.rx.total_len:
                # The sender timed out waiting for CTS and retransmitted
                # FIRST.  Re-send CTS without dropping the assembly.
                self.stats["duplicate_frames"] += 1
                self._queue_control(
                    ControlType.CTS, next_seq=1,
                    window=self.rx.window, status=0,
                )
                self.rx.deadline_ms = now_ms + self.assembly_timeout_ms
            else:
                self._queue_control(
                    ControlType.NACK, next_seq=1,
                    window=self.rx.window, status=ErrorCode.BUSY,
                )
            return

        if frame.seq != 0:
            self._queue_control(
                ControlType.NACK, next_seq=1,
                window=self.window, status=ErrorCode.SEQUENCE,
            )
            return

        total_frames = frame_count(total_len)

        if total_frames == 1:
            message = bytes(frame.chunk[:total_len])
            if len(message) != total_len:
                self._queue_control(ControlType.ABORT, next_seq=0, window=0,
                                    status=ErrorCode.LENGTH)
                return

            # A duplicate FIRST may be caused by a lost single-frame ACK.
            if (self.completed is not None and
                    self.completed.total_frames == 1 and
                    self.completed.total_len == total_len and
                    self.completed.payload == message and
                    now_ms <= self.completed.expires_at_ms):
                self.stats["duplicate_frames"] += 1
                self._queue_control(ControlType.ACK, next_seq=1,
                                    window=self.window, status=0)
                return

            self.completed = None
            self.received.append(message)
            self.stats["rx_messages"] += 1
            self.stats["rx_frames"] += 1
            self._queue_control(ControlType.ACK, next_seq=1,
                                window=self.window, status=0)
            self.completed = _CompletedMessage(
                total_len=total_len,
                total_frames=1,
                window=self.window,
                expires_at_ms=now_ms + self.completed_cache_ms,
                payload=message,
            )
            return

        # Multi-frame FIRST: store the first four payload bytes.
        self.completed = None
        self.stats["rx_frames"] += 1
        self.rx = _RxAssembly(
            total_len=total_len,
            total_frames=total_frames,
            window=self.window,
            payload=bytearray(frame.chunk[:4]),
        )
        self.rx.deadline_ms = now_ms + self.assembly_timeout_ms
        self._queue_control(ControlType.CTS, next_seq=1,
                            window=self.window, status=0)

    def _handle_cont(self, frame, now_ms):
        if self.rx is None:
            if (self.completed is not None and
                    now_ms <= self.completed.expires_at_ms and
                    self._is_completed_duplicate(frame.seq)):
                self.stats["duplicate_frames"] += 1
                self._queue_control(
                    ControlType.ACK,
                    next_seq=self.completed.total_frames & 0xFF,
                    window=self.completed.window, status=0,
                )
            else:
                self.stats["invalid_frames"] += 1
            return

        expected = self.rx.next_expected_index & 0xFF

        if frame.seq == expected:
            remaining = self.rx.total_len - len(self.rx.payload)
            take = min(6, remaining)
            self.rx.payload.extend(frame.chunk[:take])
            self.rx.next_expected_index += 1
            self.rx.received_since_ack += 1
            self.stats["rx_frames"] += 1

            if self.rx.next_expected_index >= self.rx.total_frames:
                self._finalize_rx(now_ms)
            elif self.rx.received_since_ack >= self.rx.window:
                self._queue_control(
                    ControlType.ACK,
                    next_seq=self.rx.next_expected_index & 0xFF,
                    window=self.rx.window, status=0,
                )
                self.rx.received_since_ack = 0
                self.rx.deadline_ms = now_ms + self.assembly_timeout_ms
            else:
                self.rx.deadline_ms = now_ms + self.assembly_timeout_ms
            return

        if self._is_recent_duplicate(frame.seq):
            self.stats["duplicate_frames"] += 1
            self._queue_control(ControlType.ACK, next_seq=expected,
                                window=self.rx.window, status=0)
            return

        self._queue_control(ControlType.NACK, next_seq=expected,
                            window=self.rx.window,
                            status=ErrorCode.SEQUENCE)

    def _finalize_rx(self, now_ms):
        assembly = self.rx
        self.rx = None

        if len(assembly.payload) != assembly.total_len:
            self._queue_control(ControlType.ABORT, next_seq=0, window=0,
                                status=ErrorCode.LENGTH)
            return

        message = bytes(assembly.payload)
        self.received.append(message)
        self.stats["rx_messages"] += 1
        self._queue_control(
            ControlType.ACK,
            next_seq=assembly.total_frames & 0xFF,
            window=assembly.window, status=0,
        )
        self.completed = _CompletedMessage(
            total_len=assembly.total_len,
            total_frames=assembly.total_frames,
            window=assembly.window,
            expires_at_ms=now_ms + self.completed_cache_ms,
            payload=None,
        )

    # -- control frame handling --------------------------------------------

    def _handle_control(self, frame, now_ms):
        self.stats["rx_control_frames"] += 1
        if frame.control == ControlType.NACK:
            self.stats["nacks_received"] += 1
        elif frame.control == ControlType.ABORT:
            self.stats["aborts_received"] += 1

        if self.tx is None:
            return

        if frame.control == ControlType.CTS:
            self._handle_cts(frame, now_ms)
        elif frame.control == ControlType.ACK:
            self._handle_ack(frame, now_ms)
        elif frame.control == ControlType.NACK:
            self._handle_nack(frame, now_ms)
        elif frame.control == ControlType.ABORT:
            self._handle_abort(frame)

    def _handle_cts(self, frame, now_ms):
        message = self.tx
        if message.state != TxState.WAIT_CTS:
            return
        if frame.status != 0 or not 1 <= frame.window <= 8:
            self.stats["invalid_frames"] += 1
            return

        index = self._resolve_ack_index(message, frame.next_seq)
        if index is None or index < 1:
            self.stats["invalid_frames"] += 1
            return

        message.window = frame.window
        message.last_acked_index = index
        message.next_send_index = index

        if index >= message.total_frames:
            self._complete_tx(message)
        else:
            self._send_window(message, index, now_ms)

    def _handle_ack(self, frame, now_ms):
        message = self.tx
        if message.state != TxState.WAIT_ACK:
            return
        if frame.status != 0 or not 1 <= frame.window <= 8:
            self.stats["invalid_frames"] += 1
            return

        index = self._resolve_ack_index(message, frame.next_seq)
        if index is None:
            self.stats["invalid_frames"] += 1
            return

        message.last_acked_index = index
        message.next_send_index = index

        if index == message.total_frames:
            self._complete_tx(message)
        elif index < message.total_frames:
            self._send_window(message, index, now_ms)

    def _handle_nack(self, frame, now_ms):
        message = self.tx
        retryable = (ErrorCode.TIMEOUT, ErrorCode.SEQUENCE, ErrorCode.BUSY)

        if frame.status not in [int(value) for value in retryable]:
            self._fail_tx(message, frame.status)
            return

        if message.retries_used >= self.max_retries:
            self._fail_tx(message, frame.status)
            return

        message.retries_used += 1
        self.stats["retries"] += 1

        if message.state == TxState.WAIT_CTS:
            self._queue_first_frame(message, now_ms)
            return

        if message.total_frames == 1:
            self._queue_first_frame(message, now_ms)
            return

        if frame.status == ErrorCode.SEQUENCE:
            index = self._resolve_ack_index(message, frame.next_seq,
                                            include_start=True)
            if index is None:
                index = message.last_acked_index
            message.last_acked_index = index
            message.next_send_index = index
            if index >= message.total_frames:
                self._fail_tx(message, frame.status)
                return
            self._send_window(message, index, now_ms)
        else:
            # BUSY or TIMEOUT: retransmit the current window.
            self._send_window(message, message.last_acked_index, now_ms)

    def _handle_abort(self, frame):
        message = self.tx
        reason = frame.status if frame.status != 0 else int(ErrorCode.ABORTED)
        self._fail_tx(message, reason)


class HostSession(Session):
    """RK3568 host endpoint for one (node, session) channel."""

    def __init__(self, node, session=0, **kwargs):
        super(HostSession, self).__init__(
            Role.HOST, node, session=session, **kwargs
        )


class NodeSession(Session):
    """CAN node / PC simulator endpoint for one (node, session) channel."""

    def __init__(self, node, session=0, **kwargs):
        super(NodeSession, self).__init__(
            Role.NODE, node, session=session, **kwargs
        )
