"""Opt-in Linux VM test. Run as root with the palm-ir executable as the argument."""
from contextlib import ExitStack
import fcntl
import os
import re
from pathlib import Path
import select
import struct
import subprocess
import sys
import time

# Measured L, S, Minus and Enter, with model-generated Space and Left Shift.
MINUS_DOWN = [652, 509, 105, 380, 332, 485, 286, 857, 696, 437, 491]
MINUS_UP = [660, 470, 134, 378, 131, 692, 323, 196, 93, 524, 549, 589, 460]
L_DOWN = [656, 974, 361, 273, 477, 670, 275, 428, 158, 468, 465]
L_UP = [655, 976, 160, 478, 472, 241, 99, 320, 282, 1061, 486]
S_DOWN = [660, 1085, 282, 238, 592, 550, 277, 1056, 470]
S_UP = [654, 1088, 97, 430, 584, 550, 255, 1086, 487]
SPACE_DOWN = [675, 664, 160, 355, 160, 252, 160, 973, 160, 355, 160, 664, 469]
SPACE_UP = [675, 664, 160, 767, 160, 973, 160, 355, 160, 664, 469]
ENTER_TAPS = [
    ([655, 477, 335, 1200, 359, 1102, 88, 524, 490],
     [657, 477, 330, 1213, 489, 1584, 460]),
    ([655, 477, 334, 1203, 358, 1100, 132, 480, 489],
     [655, 477, 330, 1213, 487, 1585, 460]),
]
SHIFT_DOWN = [675, 458, 160, 149, 160, 149, 263, 2724, 469]
SHIFT_UP = [675, 458, 160, 149, 160, 149, 160, 2827, 469]

KEY_MINUS, KEY_A, KEY_LEFTSHIFT, KEY_SCROLLLOCK, KEY_KP7 = 12, 30, 42, 70, 71
KEY_ENTER, KEY_S, KEY_L, KEY_SPACE = 28, 31, 38, 57
KEY_M, KEY_CAPSLOCK = 50, 58
EV_SYN, EV_KEY, BUS_I2C = 0, 1, 0x18
EVENT = struct.Struct("@llHHi")
# linux/uinput.h ioctl numbers for ARM64 and x86_64.
UI_SET_EVBIT, UI_SET_KEYBIT, UI_DEV_SETUP = 0x40045564, 0x40045565, 0x405C5503
UI_DEV_CREATE, UI_GET_SYSNAME_128 = 0x5501, 0x8080552C


def mock_keyboard(device, symbol_codes):
    fcntl.ioctl(device, UI_SET_EVBIT, EV_KEY)
    for code in {KEY_A, KEY_LEFTSHIFT, KEY_L, KEY_S, KEY_ENTER, KEY_SPACE, *symbol_codes}:
        fcntl.ioctl(device, UI_SET_KEYBIT, code)
    setup = struct.pack("=HHHH80sI", BUS_I2C, 1, 1, 1, b"tca8418c", 0)
    fcntl.ioctl(device, UI_DEV_SETUP, setup)
    fcntl.ioctl(device, UI_DEV_CREATE)
    sysname = bytearray(128)
    fcntl.ioctl(device, UI_GET_SYSNAME_128, sysname)
    entry = Path("/sys/class/input") / sysname.split(b"\0")[0].decode()
    deadline = time.monotonic() + 3
    while time.monotonic() < deadline:
        for node in entry.glob("event*"):
            path = Path("/dev/input") / node.name
            if path.exists():
                return path
        time.sleep(0.02)
    raise RuntimeError("The kernel did not create an input node for the mock keyboard")


def send(tx, frame):
    packet = struct.pack(f"={len(frame)}I", *frame)
    if os.write(tx, packet) != len(packet):
        raise RuntimeError("Short write to rc-loopback")


def check_keys(reader, *keys):
    expected = [ev for code, val in keys for ev in [(EV_KEY, code, val), (EV_SYN, 0, 0)]]
    # Require the release before the two-second lost-frame watchdog runs.
    deadline = time.monotonic() + 1
    events = []
    while len(events) < len(expected):
        remaining = max(0, deadline - time.monotonic())
        if not select.select([reader], [], [], remaining)[0]:
            raise AssertionError(f"Expected {expected}, observed {events}")
        events.extend(event[2:] for event in EVENT.iter_unpack(os.read(reader, EVENT.size * 16)))
    assert events == expected, (expected, events)


def wait_driver_ready(proc):
    deadline = time.monotonic() + 2
    startup = bytearray()
    while not startup.endswith(b" Press Ctrl-C to stop.\n"):
        remaining = deadline - time.monotonic()
        if remaining <= 0 or not select.select([proc.stderr], [], [], remaining)[0]:
            raise AssertionError(f"Timed out waiting for driver startup: {startup!r}")
        # Leave subsequent diagnostics in the pipe for communicate().
        byte = os.read(proc.stderr.fileno(), 1)
        if not byte:
            raise AssertionError(f"Driver exited during startup: {startup!r}")
        startup.extend(byte)
    assert re.fullmatch(rb"palm-ir \S+", startup.splitlines()[0]), startup


def loopback_receiver(cleanup):
    for module in ("uinput", "rc-loopback"):
        if not (Path("/sys/module") / module.replace("-", "_")).exists():
            subprocess.run(["modprobe", module], check=True)
            cleanup.callback(subprocess.run, ["modprobe", "-r", module], check=True)
    rc = next(path for path in Path("/sys/class/rc").glob("rc*")
              if "DRV_NAME=rc-loopback" in (path / "uevent").read_text())
    return Path("/dev") / next(rc.glob("lirc*")).name


def exercise_device(program, lirc, symbol_codes, minus, underscore):
    with ExitStack() as stack:
        device = stack.enter_context(open("/dev/uinput", "wb", buffering=0))
        keyboard = mock_keyboard(device, {*symbol_codes, KEY_M, KEY_CAPSLOCK})
        reader = stack.enter_context(open(keyboard, "rb", buffering=0)).fileno()
        tx = stack.enter_context(open(lirc, "wb", buffering=0)).fileno()
        proc = stack.enter_context(subprocess.Popen(
            [program, f"--builtin={keyboard}", "--ssh", "--verbose", lirc],
            stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.PIPE))
        try:
            wait_driver_ready(proc)
            for code, down, up in [
                (KEY_L, L_DOWN, L_UP), (KEY_S, S_DOWN, S_UP),
                (KEY_SPACE, SPACE_DOWN, SPACE_UP), (minus, MINUS_DOWN, MINUS_UP),
                (KEY_L, L_DOWN, L_UP),
            ]:
                send(tx, down)
                check_keys(reader, (code, 1))
                send(tx, up)
                check_keys(reader, (code, 0))
            for down, up in ENTER_TAPS:
                send(tx, down)
                assert not select.select([reader], [], [], 0.08)[0], "Enter press emitted before release"
                send(tx, up)
                check_keys(reader, (KEY_ENTER, 1), (KEY_ENTER, 0))
            # Test a repeated minus and Shift+Minus with Shift released first.
            for frame, code, value in [
                (MINUS_DOWN, minus, 1), (MINUS_UP, minus, 0),
                (SHIFT_DOWN, KEY_LEFTSHIFT, 1), (MINUS_DOWN, underscore, 1),
                (SHIFT_UP, KEY_LEFTSHIFT, 0), (MINUS_UP, underscore, 0),
            ]:
                send(tx, frame)
                check_keys(reader, (code, value))
            proc.terminate()
            output, log = proc.communicate(timeout=3)
            assert proc.returncode == 0 and output == b"ls -l\n\n-_", (output, log)
            assert not select.select([reader], [], [], 0.1)[0], "Extra or stuck key"
        finally:
            if proc.poll() is None:
                proc.kill()


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit("usage: python3 tests/test_builtin_minus.py ./build/palm-ir")
    keymap = Path("/usr/share/keymaps/tca8418_keypad_m5stack_keymap.map")
    if keymap.is_file():
        symbols = {}
        for line in keymap.read_text().splitlines():
            match = re.match(r"\s*keycode\s+(\d+)\s*=\s*(minus|underscore)\b", line)
            if match:
                symbols.setdefault(match[2], int(match[1]))
        minus, underscore = symbols["minus"], symbols["underscore"]
        # Also advertise modern codes so this checks precedence of the file.
        mapped = [({KEY_KP7, KEY_SCROLLLOCK, minus, underscore}, minus, underscore)]
    else:
        mapped = [({minus, underscore}, minus, underscore) for minus, underscore in
                  [(KEY_KP7, KEY_SCROLLLOCK), (196, 212), (196, 207)]]
    native = ({KEY_MINUS, *mapped[0][0]}, KEY_MINUS, KEY_MINUS)
    program = Path(sys.argv[1]).resolve(strict=True)
    with ExitStack() as cleanup:
        receiver = loopback_receiver(cleanup)
        for codes, minus, underscore in [*mapped, native]:
            exercise_device(program, receiver, codes, minus, underscore)
            print(f"PASS: ls -l, both recorded Enter taps, repeated Minus and Shift+Minus using codes {minus}/{underscore}")
