import binascii
import json
import os
import shutil
import socket
import struct
import subprocess
import tempfile
import time
import unittest

PROJECT_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SERVICE_BINARY = os.path.join(PROJECT_ROOT, "build", "ecl-usb-service")


def make_frame(device_id=1, frequency_hz=1000, timestamp_ms=12345, values=(0.1, 1.2, 0.2, 1.3)):
    count = len(values)
    body = bytearray([0x55, 0xAA])
    body += struct.pack("<H", 19 + 4 * count)
    body.append(device_id)
    body += struct.pack("<IIH", frequency_hz, timestamp_ms, count)
    for value in values:
        body += struct.pack("<f", value)
    body += struct.pack("<H", binascii.crc_hqx(body, 0xFFFF))
    body += b"\r\n"
    return bytes(body)


class JsonLineReader:
    def __init__(self, sock):
        self.sock = sock
        self.buffer = bytearray()

    def read_until(self, predicate, timeout=3.0, description="message"):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            while b"\n" in self.buffer:
                line, rest = bytes(self.buffer).split(b"\n", 1)
                self.buffer = bytearray(rest)
                if not line.strip():
                    continue
                message = json.loads(line.decode("utf-8"))
                if predicate(message):
                    return message
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                break
            self.sock.settimeout(min(0.2, remaining))
            try:
                chunk = self.sock.recv(65536)
            except socket.timeout:
                continue
            if not chunk:
                raise EOFError("socket closed while waiting for %s" % description)
            self.buffer += chunk
        raise AssertionError("timeout waiting for %s" % description)

    def read_type(self, message_type, timeout=3.0):
        return self.read_until(lambda item: item.get("type") == message_type,
                               timeout=timeout,
                               description=message_type)

    def read_stats(self, predicate=lambda stats: True, timeout=3.0):
        return self.read_until(
            lambda item: item.get("type") == "stats" and predicate(item),
            timeout=timeout,
            description="stats",
        )


@unittest.skipUnless(os.path.isfile(SERVICE_BINARY), "build build/ecl-usb-service first")
class EclUsbServiceIntegrationTest(unittest.TestCase):
    def setUp(self):
        self.temp_dir = tempfile.mkdtemp(prefix="ecl-usb-service-test-")
        self.socket_path = os.path.join(self.temp_dir, "run", "ecl-gateway", "usb.sock")
        self.device_link = os.path.join(self.temp_dir, "ttyACM0")
        self.device_pattern = os.path.join(self.temp_dir, "ttyACM*")
        self.log_path = os.path.join(self.temp_dir, "service.log")
        self.process = None
        self.clients = []
        self.master_fd = None
        self.slave_fd = None

    def tearDown(self):
        for client in self.clients:
            try:
                client.close()
            except Exception:
                pass
        if self.master_fd is not None:
            try:
                os.close(self.master_fd)
            except OSError:
                pass
        if self.slave_fd is not None:
            try:
                os.close(self.slave_fd)
            except OSError:
                pass
        if self.process is not None:
            if self.process.poll() is None:
                self.process.terminate()
                try:
                    self.process.wait(timeout=3)
                except subprocess.TimeoutExpired:
                    self.process.kill()
                    self.process.wait(timeout=3)
        shutil.rmtree(self.temp_dir, ignore_errors=True)

    def log_text(self):
        try:
            with open(self.log_path, "r", encoding="utf-8", errors="replace") as handle:
                return handle.read()
        except OSError:
            return ""

    def start_service(self):
        log_file = open(self.log_path, "wb")
        try:
            self.process = subprocess.Popen(
                [
                    SERVICE_BINARY,
                    "--device", self.device_pattern,
                    "--socket", self.socket_path,
                    "--reconnect-ms", "100",
                    "--stats-interval-ms", "200",
                ],
                stdout=log_file,
                stderr=subprocess.STDOUT,
            )
        finally:
            log_file.close()

        deadline = time.monotonic() + 5.0
        while time.monotonic() < deadline:
            if self.process.poll() is not None:
                self.fail("service exited early:\n" + self.log_text())
            if os.path.exists(self.socket_path):
                try:
                    sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
                    sock.settimeout(0.3)
                    sock.connect(self.socket_path)
                    self.clients.append(sock)
                    return sock
                except OSError:
                    sock.close()
            time.sleep(0.03)
        self.fail("service socket did not become ready:\n" + self.log_text())

    def attach_pty(self):
        master_fd, slave_fd = os.openpty()
        slave_name = os.ttyname(slave_fd)
        if os.path.lexists(self.device_link):
            os.unlink(self.device_link)
        os.symlink(slave_name, self.device_link)
        self.master_fd = master_fd
        self.slave_fd = slave_fd

    def write_master(self, data):
        self.assertIsNotNone(self.master_fd)
        view = memoryview(data)
        while view:
            written = os.write(self.master_fd, view)
            view = view[written:]

    def attach_client(self):
        sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        sock.settimeout(0.3)
        sock.connect(self.socket_path)
        self.clients.append(sock)
        return JsonLineReader(sock)

    def test_frames_stats_and_usb_reconnect(self):
        first = JsonLineReader(self.start_service())
        hello = first.read_type("hello")
        self.assertEqual(hello["service"], "ecl-usb-service")
        first.read_stats(lambda stats: stats["connected"] is False)

        # The service must start and stay alive before the USB device exists.
        self.attach_pty()
        first.read_stats(lambda stats: stats["connected"] is True)

        # Valid frame, then two frames in one stream write.
        self.write_master(make_frame())
        frame = first.read_type("ecl_frame")
        self.assertEqual(frame["device_id"], 1)
        self.assertEqual(frame["sample_frequency_hz"], 1000)
        self.assertEqual(frame["timestamp_ms"], 12345)
        self.assertEqual(len(frame["values"]), 4)
        for actual, expected in zip(frame["values"], [0.1, 1.2, 0.2, 1.3]):
            self.assertAlmostEqual(actual, expected, places=5)

        ecl = make_frame(2, 2000, 67890, (0.5, -1.25, 3.5))
        self.write_master(ecl + ecl)
        second_frame = first.read_type("ecl_frame")
        third_frame = first.read_type("ecl_frame")
        self.assertEqual(second_frame["device_id"], 2)
        self.assertEqual(second_frame["timestamp_ms"], 67890)
        self.assertEqual(third_frame["device_id"], 2)
        self.assertAlmostEqual(third_frame["values"][1], -1.25, places=5)
        first.read_stats(lambda stats: stats["valid_frames"] >= 3)

        # Gateway/client restart: no client is connected while another frame arrives.
        first.sock.close()
        self.write_master(make_frame(1, 1000, 111, (7.0,)))
        time.sleep(0.25)
        second = self.attach_client()
        second.read_type("hello")
        second.read_stats(lambda stats: stats["valid_frames"] >= 4)

        # Parser error statistics are exposed through the same IPC socket.
        bad_crc = bytearray(make_frame())
        bad_crc[15] ^= 0x01
        self.write_master(bytes(bad_crc))
        second.read_stats(lambda stats: stats["crc_errors"] >= 1)

        bad_footer = bytearray(make_frame())
        bad_footer[-1] = 0x00
        self.write_master(bytes(bad_footer))
        second.read_stats(lambda stats: stats["footer_errors"] >= 1)

        self.write_master(bytes([0x55, 0xAA, 0x00, 0x00]))
        second.read_stats(lambda stats: stats["length_errors"] >= 1)

        self.write_master(make_frame(2, 1000, 222, (9.0,)))
        second.read_type("ecl_frame")

        # Simulate unplug: close the old PTY master and remove the device path.
        os.close(self.master_fd)
        self.master_fd = None
        if self.slave_fd is not None:
            os.close(self.slave_fd)
            self.slave_fd = None
        os.unlink(self.device_link)
        second.read_stats(lambda stats: stats["disconnects"] >= 1 and stats["connected"] is False)

        # Simulate re-enumeration on a new PTY pointing at the same configured path.
        self.attach_pty()
        second.read_stats(lambda stats: stats["reconnects"] >= 1 and stats["connected"] is True)
        self.write_master(make_frame(1, 1000, 333, (4.0,)))
        recovered = second.read_type("ecl_frame")
        self.assertEqual(recovered["timestamp_ms"], 333)

        # Two clients receive broadcast frames.
        third = self.attach_client()
        third.read_type("hello")
        self.write_master(make_frame(2, 1000, 444, (5.0,)))
        self.assertEqual(second.read_type("ecl_frame")["timestamp_ms"], 444)
        self.assertEqual(third.read_type("ecl_frame")["timestamp_ms"], 444)

        self.process.terminate()
        self.process.wait(timeout=3)
        self.assertEqual(self.process.returncode, 0, self.log_text())
        self.assertFalse(os.path.exists(self.socket_path))


if __name__ == "__main__":
    unittest.main()
