"""Replay Palm Start and Fn+1 through Linux evdev and use their SSH bytes in vi."""

from contextlib import ExitStack
import fcntl
import os
from pathlib import Path
import select
import struct
import subprocess
import sys
import tempfile
import termios
import time

from test_builtin_minus import check_keys, loopback_receiver, mock_keyboard, send, wait_driver_ready
from test_builtin_row import EVIOCGRAB, captured_taps


KEY_ESC, KEY_1, KEY_F1, KEY_HOME = 1, 2, 59, 102


def replay_escape(program, lirc):
    fixture = Path(__file__).with_name("palm-fn-one.tsv")
    frames = [line.split("\t") for line in fixture.read_text().splitlines() if not line.startswith("#")]
    assert [(label, edge) for label, _, edge, _ in frames] == [
        ("FN", "down"), ("FN", "down"), ("1", "down"), ("1", "up"), ("FN", "up")]
    fn_down, fn_repeat, one_down, one_up, fn_up = [list(map(int, row[3].split())) for row in frames]
    starts = captured_taps("palm-start.tsv")
    assert [code for code, _, _ in starts] == [KEY_ESC] * 11
    with ExitStack() as stack:
        device = stack.enter_context(open("/dev/uinput", "wb", buffering=0))
        # The user's built-in keyboard advertises Escape and lacks Left Meta.
        keyboard = mock_keyboard(device, [KEY_ESC, KEY_1, KEY_F1, KEY_HOME])
        reader = stack.enter_context(open(keyboard, "rb", buffering=0)).fileno()
        fcntl.ioctl(reader, EVIOCGRAB, 1)
        tx = stack.enter_context(open(lirc, "wb", buffering=0)).fileno()
        proc = stack.enter_context(subprocess.Popen(
            [program, f"--builtin={keyboard}", "--ssh", lirc], stdin=subprocess.DEVNULL,
            stdout=subprocess.PIPE, stderr=subprocess.PIPE))
        try:
            wait_driver_ready(proc)
            for frame in (fn_down, fn_repeat):
                send(tx, frame)
                assert not select.select([reader], [], [], 0.08)[0], "Fn produced a key"
            send(tx, one_down)
            check_keys(reader, (KEY_ESC, 1))
            send(tx, one_up)
            check_keys(reader, (KEY_ESC, 0))
            send(tx, fn_up)
            assert not select.select([reader], [], [], 0.08)[0], "Fn release produced a key"

            # A second chord releases Fn first. The held 1 still owns Escape.
            send(tx, fn_down)
            assert not select.select([reader], [], [], 0.08)[0], "Fn produced a key"
            send(tx, one_down)
            check_keys(reader, (KEY_ESC, 1))
            send(tx, fn_up)
            assert not select.select([reader], [], [], 0.08)[0], "Fn released Escape early"
            send(tx, one_up)
            check_keys(reader, (KEY_ESC, 0))
            send(tx, one_down)
            check_keys(reader, (KEY_1, 1))
            send(tx, one_up)
            check_keys(reader, (KEY_1, 0))
            for _, down, up in starts:
                send(tx, down)
                check_keys(reader, (KEY_ESC, 1))
                send(tx, up)
                check_keys(reader, (KEY_ESC, 0))
            proc.terminate()
            output, log = proc.communicate(timeout=3)
            assert proc.returncode == 0 and output == b"\x1b\x1b1" + b"\x1b" * 11, (output, log)
            assert not select.select([reader], [], [], 0.1)[0], "Extra key at shutdown"
            return output[:1], output[3:4]
        finally:
            if proc.poll() is None:
                proc.kill()


def check_vi(keystrokes, expected, initial=b""):
    with tempfile.TemporaryDirectory() as directory, ExitStack() as stack:
        document = Path(directory) / "sample"
        document.write_bytes(initial)
        master, slave = os.openpty()
        stack.callback(os.close, master)
        stack.callback(os.close, slave)
        fcntl.ioctl(slave, termios.TIOCSWINSZ, struct.pack("HHHH", 24, 80, 0, 0))
        proc = stack.enter_context(subprocess.Popen(
            ["vi", str(document)], stdin=slave, stdout=slave, stderr=slave,
            env={"PATH": os.defpath, "HOME": directory, "TERM": "vt100", "LC_ALL": "C"}))
        try:
            deadline = time.monotonic() + 4
            while termios.tcgetattr(slave)[3] & termios.ICANON:
                assert proc.poll() is None and time.monotonic() < deadline, "vi did not start"
                time.sleep(0.02)
            os.write(master, keystrokes + b":wq\r")
            assert proc.wait(timeout=5) == 0
            actual = document.read_bytes()
            assert actual == expected, (actual, expected)
        finally:
            if proc.poll() is None:
                proc.kill()


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit("usage: python3 tests/test_builtin_escape.py ./build/palm-ir")
    with ExitStack() as cleanup:
        fn_escape, start_escape = replay_escape(Path(sys.argv[1]).resolve(strict=True), loopback_receiver(cleanup))
    # 'x' in normal mode deletes the 'c'.
    for escape in (fn_escape, start_escape):
        check_vi(b"iabc" + escape + b"x", b"ab\n")
    print("PASS: Fn+1 and all eleven Start taps produced KEY_ESC; both keys left vi insert mode")
