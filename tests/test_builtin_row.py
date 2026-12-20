"""Opt-in ARM64/x86_64 Linux VM replay on a uinput TCA8418 and rc-loopback."""

from contextlib import ExitStack
import fcntl
from pathlib import Path
import select
import subprocess
import sys
import time

from test_builtin_minus import (
    SHIFT_DOWN, SHIFT_UP, check_keys, loopback_receiver, mock_keyboard, send, wait_driver_ready,
)


KEY_5, KEY_6 = 6, 7
EVIOCGRAB = 0x40044590  # Linux ARM64/x86_64


def captured_taps(filename="palm-first-row.tsv"):
    fixture = Path(__file__).with_name(filename)
    lines = [line.split("\t") for line in fixture.read_text().splitlines() if not line.startswith("#")]
    return [(int(down[1]), list(map(int, down[3].split())), list(map(int, up[3].split())))
            for down, up in zip(lines[::2], lines[1::2])]


def send_pair(tx, down, up):
    send(tx, down)
    time.sleep(0.06)
    send(tx, up)


def check_row(tx, reader, taps, plain, shifted):
    for with_shift in (False, True):
        if with_shift:
            send(tx, SHIFT_DOWN)
            check_keys(reader, (42, 1))
        targets = shifted if with_shift else plain
        for code, down, up in taps:
            send_pair(tx, down, up)
            target = targets.get(code, code)
            check_keys(reader, (target, 1), (target, 0))
    send(tx, SHIFT_UP)
    check_keys(reader, (42, 0))


def replay_fixture(program, lirc, symbol_codes, plain, shifted, fixture, expected):
    taps = captured_taps(fixture)
    with ExitStack() as stack:
        device = stack.enter_context(open("/dev/uinput", "wb", buffering=0))
        keyboard = mock_keyboard(device, symbol_codes)
        reader = stack.enter_context(open(keyboard, "rb", buffering=0)).fileno()
        # Some Cardputer symbol codes are system keys such as KEY_SUSPEND on Linux.
        fcntl.ioctl(reader, EVIOCGRAB, 1)
        tx = stack.enter_context(open(lirc, "wb", buffering=0)).fileno()
        proc = stack.enter_context(subprocess.Popen(
            [program, f"--builtin={keyboard}", "--ssh", lirc], stdin=subprocess.DEVNULL,
            stdout=subprocess.PIPE, stderr=subprocess.PIPE))
        try:
            wait_driver_ready(proc)
            check_row(tx, reader, taps, plain, shifted)
            proc.terminate()
            output, log = proc.communicate(timeout=3)
            assert proc.returncode == 0 and output == expected, (output, log)
            assert not select.select([reader], [], [], 0.1)[0], "Extra or stuck key"
        finally:
            if proc.poll() is None:
                proc.kill()


def replay(program, lirc, symbol_codes, plain, shifted):
    taps = captured_taps()
    capabilities = set(range(2, 12)) | {14, *symbol_codes}
    with ExitStack() as stack:
        device = stack.enter_context(open("/dev/uinput", "wb", buffering=0))
        keyboard = mock_keyboard(device, capabilities)
        reader = stack.enter_context(open(keyboard, "rb", buffering=0)).fileno()
        tx = stack.enter_context(open(lirc, "wb", buffering=0)).fileno()
        # Separate stdout/stderr, as when saving the SSH text stream.
        proc = stack.enter_context(subprocess.Popen(
            [program, f"--builtin={keyboard}", "--ssh", lirc], stdin=subprocess.DEVNULL,
            stdout=subprocess.PIPE, stderr=subprocess.PIPE))
        try:
            wait_driver_ready(proc)
            check_row(tx, reader, taps, plain, shifted)
            # Interleave the follow-up captures with the original 5 tap.
            by_code = {tap[0]: tap for tap in taps}
            five = by_code[KEY_5]
            sixes = captured_taps("palm-repeat-six.tsv")
            for code, down, up in [five, *sixes[:2], five, *sixes[2:], five]:
                send_pair(tx, down, up)
                check_keys(reader, (code, 1), (code, 0))
            # Cross every captured 6 with the original 5 in both directions.
            _, five_down, five_up = five
            for _, six_down, six_up in [by_code[KEY_6], *sixes]:
                for down, up in [(five_down, six_up), (six_down, five_up)]:
                    send_pair(tx, down, up)
                    assert not select.select([reader], [], [], 0.1)[0], "Guessed 5 or 6"
            proc.terminate()
            output, log = proc.communicate(timeout=3)
            expected = b"\x601234567890-=\x7f~!@#$%^&*()_+\x7f56656665"
            assert proc.returncode == 0 and output == expected, (output, log)
            assert not select.select([reader], [], [], 0.1)[0], "Extra or stuck key"
        finally:
            if proc.poll() is None:
                proc.kill()


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit("usage: python3 tests/test_builtin_row.py ./build/palm-ir")
    program = Path(sys.argv[1]).resolve(strict=True)
    layout = Path("/usr/share/keymaps/tca8418_keypad_m5stack_keymap.map")
    if layout.exists():
        sys.exit("Run this factory-default test in a VM without an installed Cardputer keymap")
    with ExitStack() as cleanup:
        lirc = loopback_receiver(cleanup)
        replay(program, lirc, [41, 55, 69, 70, 71, 72, 73],
               {41: 69, 12: 71, 13: 73}, {41: 55, 12: 70, 13: 72})
        replay(program, lirc, [193, 194, 195, 196, 209, 212],
               {41: 194, 12: 196, 13: 209}, {41: 193, 12: 212, 13: 195})
    print("PASS: all 14 row keys with and without Shift, and 56656665 through stock and legacy keyboards and SSH")
