"""Replay the screen-shell startup command from an SSH PTY to a simulated TCA8418."""

from contextlib import ExitStack
import fcntl
import os
from pathlib import Path
import subprocess
import sys
import termios
import time

from test_builtin_minus import KEY_LEFTSHIFT, check_keys, loopback_receiver, mock_keyboard
from test_builtin_row import EVIOCGRAB


def forward_command(program, receiver, tilde, slash, question, minus, capabilities):
    command = "~/palm-ir --terminal\r"
    keys = {"~": tilde, "/": slash, "?": question, "-": minus, " ": 57, "\r": 28,
            "p": 25, "a": 30, "l": 38, "m": 50, "i": 23, "r": 19, "t": 20,
            "e": 18, "n": 49}
    with ExitStack() as stack:
        device = stack.enter_context(open("/dev/uinput", "wb", buffering=0))
        keyboard = mock_keyboard(device, set(keys.values()) | capabilities)
        reader = stack.enter_context(open(keyboard, "rb", buffering=0)).fileno()
        fcntl.ioctl(reader, EVIOCGRAB, 1)
        master, slave = os.openpty()
        stack.callback(os.close, master)
        stack.callback(os.close, slave)

        def claim_tty():
            os.setsid()
            fcntl.ioctl(0, termios.TIOCSCTTY, 0)

        proc = stack.enter_context(subprocess.Popen(
            [program, f"--builtin={keyboard}", "--ssh", "--verbose", receiver],
            stdin=slave, stdout=subprocess.PIPE, stderr=subprocess.PIPE, preexec_fn=claim_tty))
        try:
            end = time.monotonic() + 2
            while termios.tcgetattr(slave)[3] & termios.ICANON:
                assert proc.poll() is None and time.monotonic() < end, "SSH input did not start"
                time.sleep(0.01)
            for char in command + "?":
                os.write(master, char.encode())
                code = keys[char]
                events = [(code, 1), (code, 0)]
                if char in "~?":
                    events = [(KEY_LEFTSHIFT, 1), *events, (KEY_LEFTSHIFT, 0)]
                check_keys(reader, *events)
            os.write(master, b"\x03")
            output, log = proc.communicate(timeout=3)
            assert proc.returncode == 0 and output == b"~/palm-ir --terminal\n?", (output, log)
        finally:
            if proc.poll() is None:
                proc.kill()


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit("usage: python3 tests/test_ssh_terminal_command.py ./build/palm-ir")
    if Path("/usr/share/keymaps/tca8418_keypad_m5stack_keymap.map").exists():
        sys.exit("Run this factory-default test in a VM without an installed Cardputer keymap")
    with ExitStack() as cleanup:
        program = Path(sys.argv[1]).resolve(strict=True)
        receiver = loopback_receiver(cleanup)
        # Modern hardware advertises 53 but uses it for the left parenthesis.
        forward_command(program, receiver, 55, 92, 93, 71, {53, 69})
        forward_command(program, receiver, 193, 197, 213, 196, {194, 216})
        forward_command(program, receiver, 193, 197, 208, 196, {194, 206})
        forward_command(program, receiver, 41, 53, 53, 12, set())
    print("PASS: SSH forwarded ~/palm-ir --terminal, Enter and ? on four keyboard layouts")
