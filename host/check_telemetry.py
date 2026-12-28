#!/usr/bin/env python3
"""Chunk 4.5: Verify seq_id continuity from NUC140 UART1 telemetry frames.

Reads lines formatted as:
    seq=<seq_id>,ts=<timestamp>,val=<sample>
at 115200 baud for 2 minutes (default 120 s) and verifies zero dropped frames.
Uses pyserial if installed, or macOS/Linux standard-library termios otherwise.
"""

from __future__ import annotations

import argparse
import glob
import os
import re
import select
import sys
import time
from dataclasses import dataclass, field

FRAME_RE = re.compile(r"seq=(\d+),ts=(\d+),val=(\d+)")


@dataclass
class FrameGap:
    expected: int
    received: int
    dropped: int


@dataclass
class TelemetryStats:
    total_frames: int = 0
    dropped_frames: int = 0
    malformed_lines: int = 0
    first_seq: int | None = None
    last_seq: int | None = None
    first_ts: int | None = None
    last_ts: int | None = None
    min_sample: int | None = None
    max_sample: int | None = None
    gaps: list[FrameGap] = field(default_factory=list)

    def record_line(self, line: str, *, allow_partial_startup: bool = False) -> tuple[int, int, int] | None:
        """Parse one line and update continuity statistics."""
        match = FRAME_RE.fullmatch(line.strip())
        if match is None:
            if not allow_partial_startup and line.strip():
                self.malformed_lines += 1
            return None

        seq_id = int(match.group(1))
        timestamp = int(match.group(2))
        sample = int(match.group(3))

        if self.first_seq is None:
            self.first_seq = seq_id
            self.first_ts = timestamp
        else:
            expected = (self.last_seq + 1) & 0xFFFF
            if seq_id != expected:
                missed = (seq_id - expected) & 0xFFFF
                if missed == 0:
                    missed = 1
                self.dropped_frames += missed
                self.gaps.append(FrameGap(expected=expected, received=seq_id, dropped=missed))

        self.last_seq = seq_id
        self.last_ts = timestamp
        self.total_frames += 1
        self.min_sample = sample if self.min_sample is None else min(self.min_sample, sample)
        self.max_sample = sample if self.max_sample is None else max(self.max_sample, sample)
        return seq_id, timestamp, sample


class SerialLineReader:
    """Line-buffered serial reader using pyserial if available, else POSIX termios."""

    def __init__(self, port: str, baud: int) -> None:
        self.port = port
        self.baud = baud
        self._pyserial = None
        self._fd: int | None = None
        self._buf = bytearray()

    def __enter__(self) -> SerialLineReader:
        try:
            import serial  # type: ignore

            self._pyserial = serial.Serial(self.port, self.baud, timeout=0.25)
            self._pyserial.reset_input_buffer()
            return self
        except ImportError:
            pass

        import termios

        baud_attr = f"B{self.baud}"
        if not hasattr(termios, baud_attr):
            raise ValueError(f"Unsupported baud rate without pyserial: {self.baud}")
        baud_const = getattr(termios, baud_attr)

        fd = os.open(self.port, os.O_RDONLY | os.O_NOCTTY | os.O_NONBLOCK)
        try:
            attrs = termios.tcgetattr(fd)
            # Raw 8N1 mode, no echo, no canonical line buffering, ignore modem control lines
            attrs[0] &= ~(
                termios.IGNBRK | termios.BRKINT | termios.PARMRK | termios.ISTRIP
                | termios.INLCR | termios.IGNCR | termios.ICRNL | termios.IXON
            )
            attrs[1] &= ~termios.OPOST
            attrs[2] &= ~(termios.CSIZE | termios.PARENB | termios.CSTOPB | termios.CRTSCTS)
            attrs[2] |= termios.CS8 | termios.CREAD | termios.CLOCAL
            attrs[3] &= ~(termios.ECHO | termios.ECHONL | termios.ICANON | termios.ISIG | termios.IEXTEN)
            attrs[4] = baud_const
            attrs[5] = baud_const
            attrs[6][termios.VMIN] = 0
            attrs[6][termios.VTIME] = 0
            termios.tcsetattr(fd, termios.TCSANOW, attrs)
            termios.tcflush(fd, termios.TCIFLUSH)
        except Exception:
            os.close(fd)
            raise

        self._fd = fd
        return self

    def __exit__(self, *_: object) -> None:
        if self._pyserial is not None:
            self._pyserial.close()
            self._pyserial = None
        if self._fd is not None:
            os.close(self._fd)
            self._fd = None

    def readline(self, timeout_s: float = 0.25) -> str | None:
        """Return one decoded line without trailing CR/LF, or None on timeout."""
        if self._pyserial is not None:
            raw = self._pyserial.readline()
            if not raw:
                return None
            return raw.decode("ascii", errors="replace").rstrip("\r\n")

        assert self._fd is not None
        deadline = time.monotonic() + timeout_s
        while True:
            nl_idx = self._buf.find(b"\n")
            if nl_idx != -1:
                raw_line = bytes(self._buf[:nl_idx])
                del self._buf[: nl_idx + 1]
                return raw_line.decode("ascii", errors="replace").rstrip("\r\n")

            remaining = deadline - time.monotonic()
            if remaining <= 0:
                return None

            readable, _, _ = select.select([self._fd], [], [], remaining)
            if not readable:
                return None

            chunk = os.read(self._fd, 256)
            if chunk:
                self._buf.extend(chunk)


def find_candidate_ports() -> list[str]:
    """Find likely USB-to-UART serial devices on macOS/Linux."""
    patterns = (
        "/dev/cu.usb*",
        "/dev/cu.SLAB*",
        "/dev/cu.wchusb*",
        "/dev/ttyUSB*",
        "/dev/ttyACM*",
    )
    ports: list[str] = []
    for pattern in patterns:
        ports.extend(sorted(glob.glob(pattern)))
    return ports


def run_check(port: str, baud: int, duration_s: float, verbose: bool) -> int:
    stats = TelemetryStats()
    start = time.monotonic()
    deadline = start + duration_s
    last_report = start
    discarded_first = False

    print(f"Listening on {port} at {baud} baud for {duration_s:.0f} s (Ctrl+C to stop early)...")

    try:
        with SerialLineReader(port, baud) as reader:
            while time.monotonic() < deadline:
                now = time.monotonic()
                line = reader.readline(timeout_s=min(0.25, max(0.01, deadline - now)))
                if line is None:
                    continue

                # First line read after opening mid-stream may be truncated; discard once.
                if not discarded_first:
                    discarded_first = True
                    parsed_first = FRAME_RE.fullmatch(line.strip())
                    if parsed_first is None:
                        continue

                prev_gaps = len(stats.gaps)
                parsed = stats.record_line(line)
                if parsed is not None:
                    seq_id, ts, sample = parsed
                    if len(stats.gaps) > prev_gaps:
                        gap = stats.gaps[-1]
                        print(
                            f"[GAP] expected seq={gap.expected}, got seq={gap.received} "
                            f"(dropped {gap.dropped})"
                        )
                    elif verbose:
                        print(f"seq={seq_id} ts={ts} val={sample}")

                if not verbose and (now - last_report) >= 10.0:
                    elapsed = now - start
                    print(
                        f"[{elapsed:5.1f}s] frames={stats.total_frames} "
                        f"last_seq={stats.last_seq} dropped={stats.dropped_frames}"
                    )
                    last_report = now
    except KeyboardInterrupt:
        print("\nStopped early by user.")

    elapsed = time.monotonic() - start
    print("\n--- Chunk 4.5 Telemetry Continuity Summary ---")
    print(f"Elapsed time    : {elapsed:.1f} s")
    print(f"Frames received : {stats.total_frames}")
    print(f"Seq range       : {stats.first_seq} -> {stats.last_seq}")
    print(f"Timestamp range : {stats.first_ts} -> {stats.last_ts} ticks")
    print(f"Sample range    : {stats.min_sample} .. {stats.max_sample}")
    print(f"Dropped frames  : {stats.dropped_frames}")
    print(f"Malformed lines : {stats.malformed_lines}")

    if stats.total_frames == 0:
        print("RESULT: FAIL (no valid telemetry frames received)")
        return 1
    if stats.dropped_frames > 0:
        print("RESULT: FAIL (dropped frames detected)")
        return 1
    if stats.malformed_lines > 0:
        print("RESULT: FAIL (malformed serial lines detected)")
        return 1

    print("RESULT: PASS (zero dropped frames)")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Verify NUC140 UART1 telemetry seq_id continuity for zero dropped frames."
    )
    parser.add_argument("--port", help="Serial port path (e.g. /dev/cu.usbserial-0001)")
    parser.add_argument("--baud", type=int, default=115200, help="Baud rate (default: 115200)")
    parser.add_argument(
        "--duration", type=float, default=120.0, help="Test duration in seconds (default: 120)"
    )
    parser.add_argument("-v", "--verbose", action="store_true", help="Print every received frame")
    args = parser.parse_args()

    port = args.port
    if not port:
        candidates = find_candidate_ports()
        if len(candidates) == 1:
            port = candidates[0]
        elif len(candidates) > 1:
            print("Multiple serial ports found; pass --port <device>:")
            for p in candidates:
                print(f"  {p}")
            return 2
        else:
            print("No USB serial port found under /dev/cu.usb*. Plug in UART1 adapter and pass --port.")
            return 2

    return run_check(port=port, baud=args.baud, duration_s=args.duration, verbose=args.verbose)


if __name__ == "__main__":
    sys.exit(main())
