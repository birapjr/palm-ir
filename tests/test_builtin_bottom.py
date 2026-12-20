"""Replay the captured Z through period row on Linux rc-loopback and uinput."""

from contextlib import ExitStack
import fcntl
import os
from pathlib import Path
import select
import subprocess
import sys

from test_builtin_minus import check_keys, loopback_receiver, mock_keyboard, send, wait_driver_ready
from test_builtin_row import EVIOCGRAB, captured_taps, replay_fixture


KEY_V, KEY_UP = 47, 103


def replay_repeated_v(program, lirc):
    taps = captured_taps("palm-repeat-v.tsv")
    assert [code for code, _, _ in taps] == [KEY_V] * 9
    with ExitStack() as stack:
        device = stack.enter_context(open("/dev/uinput", "wb", buffering=0))
        keyboard = mock_keyboard(device, [KEY_V, KEY_UP])
        reader = stack.enter_context(open(keyboard, "rb", buffering=0)).fileno()
        fcntl.ioctl(reader, EVIOCGRAB, 1)
        tx = stack.enter_context(open(lirc, "wb", buffering=0)).fileno()
        proc = stack.enter_context(subprocess.Popen(
            [program, f"--builtin={keyboard}", "--ssh", lirc], stdin=subprocess.DEVNULL,
            stdout=subprocess.PIPE, stderr=subprocess.PIPE))
        try:
            wait_driver_ready(proc)
            for index, (_, down, up) in enumerate(taps, 1):
                send(tx, down)
                assert not select.select([reader, proc.stdout], [], [], 0.1)[0], (
                    f"V tap {index} emitted input before release")
                send(tx, up)
                check_keys(reader, (KEY_V, 1), (KEY_V, 0))
                assert select.select([proc.stdout], [], [], 1)[0], f"Missing SSH V tap {index}"
                assert os.read(proc.stdout.fileno(), 16) == b"v", f"Wrong SSH text at V tap {index}"
            proc.terminate()
            output, log = proc.communicate(timeout=3)
            assert proc.returncode == 0 and not output, (output, log)
            assert not select.select([reader], [], [], 0.1)[0], "Extra V or Up at shutdown"
        finally:
            if proc.poll() is None:
                proc.kill()


def replay_bottom(program, lirc, symbol_codes, plain, shifted):
    # Advertise Right Alt as well, so an incorrectly decoded B would be observable.
    capabilities = {*range(44, 51), 100, *symbol_codes}
    replay_fixture(program, lirc, capabilities, plain, shifted,
                   "palm-bottom-row.tsv", b"zxcvbnm,.ZXCVBNM<>")


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit("usage: python3 tests/test_builtin_bottom.py ./build/palm-ir")
    program = Path(sys.argv[1]).resolve(strict=True)
    keymap = Path("/usr/share/keymaps/tca8418_keypad_m5stack_keymap.map")
    if keymap.exists():
        sys.exit("Run this factory-default test in a VM without an installed Cardputer keymap")
    with ExitStack() as cleanup:
        lirc = loopback_receiver(cleanup)
        replay_repeated_v(program, lirc)
        print("PASS: nine V taps each emitted a single v after release through evdev and SSH")
        replay_bottom(program, lirc, [51, 52, 71, 83, 85, 90, 91],
                      {51: 90, 52: 91}, {51: 83, 52: 85})
        replay_bottom(program, lirc, [*range(183, 203), *range(209, 218), 231, 232, 233],
                      {51: 231, 52: 232}, {51: 214, 52: 215})
        # Earliest keymap with native comma and the symbol fallback for period.
        replay_bottom(program, lirc, [51, *range(183, 214)],
                      {52: 213}, {52: 210})
        replay_bottom(program, lirc, [51, 52], {}, {})
    print("PASS: bottom row with and without Shift through built-in and SSH outputs")
