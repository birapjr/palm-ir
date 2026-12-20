"""Replay held Palm Right Shift on native and Left-Shift-only keyboards."""

from contextlib import ExitStack
import fcntl
from pathlib import Path
import select
import subprocess
import sys

from test_builtin_minus import (
    KEY_L, KEY_LEFTSHIFT, L_DOWN, L_UP, SHIFT_DOWN, SHIFT_UP,
    check_keys, loopback_receiver, mock_keyboard, send, wait_driver_ready,
)
from test_builtin_row import captured_taps, EVIOCGRAB


KEY_RIGHTSHIFT = 54


def replay(program, receiver, native_right):
    taps = captured_taps("palm-right-shift.tsv")
    assert [code for code, _, _ in taps] == [KEY_RIGHTSHIFT] * 5
    right_code = KEY_RIGHTSHIFT if native_right else KEY_LEFTSHIFT
    with ExitStack() as stack:
        device = stack.enter_context(open("/dev/uinput", "wb", buffering=0))
        keyboard = mock_keyboard(device, [right_code])
        reader = stack.enter_context(open(keyboard, "rb", buffering=0)).fileno()
        fcntl.ioctl(reader, EVIOCGRAB, 1)
        tx = stack.enter_context(open(receiver, "wb", buffering=0)).fileno()
        proc = stack.enter_context(subprocess.Popen(
            [program, f"--builtin={keyboard}", "--ssh", receiver], stdin=subprocess.DEVNULL,
            stdout=subprocess.PIPE, stderr=subprocess.PIPE))

        def transition(frame, code, value, visible=True):
            send(tx, frame)
            if visible:
                check_keys(reader, (code, value))
            else:
                assert not select.select([reader], [], [], 0.08)[0], "Extra Shift transition"

        def tap_l():
            transition(L_DOWN, KEY_L, 1)
            transition(L_UP, KEY_L, 0)

        try:
            wait_driver_ready(proc)
            for _, down, up in taps:
                transition(down, right_code, 1)
                tap_l()
                transition(up, right_code, 0)
                tap_l()

            # Release the first Shift while the second still holds uppercase.
            left = (KEY_LEFTSHIFT, SHIFT_DOWN, SHIFT_UP)
            right = (right_code, taps[0][1], taps[0][2])
            for first, second in [(left, right), (right, left)]:
                transition(first[1], first[0], 1)
                transition(second[1], second[0], 1, visible=native_right)
                transition(first[2], first[0], 0, visible=native_right)
                tap_l()
                transition(second[2], second[0], 0)
                tap_l()
            proc.terminate()
            output, log = proc.communicate(timeout=3)
            assert proc.returncode == 0 and output == b"Ll" * 7, (output, log)
            assert not select.select([reader], [], [], 0.1)[0], "Extra key at shutdown"
        finally:
            if proc.poll() is None:
                proc.kill()


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit("usage: python3 tests/test_builtin_right_shift.py ./build/palm-ir")
    with ExitStack() as cleanup:
        program = Path(sys.argv[1]).resolve(strict=True)
        receiver = loopback_receiver(cleanup)
        replay(program, receiver, native_right=True)
        replay(program, receiver, native_right=False)
    print("PASS: all five Right Shift captures and overlapping Shifts produced Ll on both layouts")
