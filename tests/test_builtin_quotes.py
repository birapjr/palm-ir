"""Replay the captured semicolon and apostrophe taps through Linux evdev and SSH."""

from contextlib import ExitStack
from pathlib import Path
import sys

from test_builtin_minus import loopback_receiver
from test_builtin_row import replay_fixture


KEY_SEMICOLON, KEY_APOSTROPHE = 39, 40


def replay_quotes(program, lirc, symbol_codes, plain, shifted):
    replay_fixture(program, lirc, symbol_codes, plain, shifted,
                   "palm-semicolon-apostrophe.tsv", b";;;'''" + b':::"""')


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit("usage: python3 tests/test_builtin_quotes.py ./build/palm-ir")
    program = Path(sys.argv[1]).resolve(strict=True)
    keymap = Path("/usr/share/keymaps/tca8418_keypad_m5stack_keymap.map")
    if keymap.exists():
        sys.exit("Run this factory-default test in a VM without an installed Cardputer keymap")
    with ExitStack() as cleanup:
        lirc = loopback_receiver(cleanup)
        # Modern stock firmware advertises 39 and 40 for numbersign and dollar.
        replay_quotes(program, lirc, [39, 40, 71, 79, 80, 81, 82],
                      {39: 79, 40: 81}, {39: 80, 40: 82})
        # 211 represents semicolon on one legacy layout and apostrophe on the other.
        replay_quotes(program, lirc, [*range(183, 203), *range(209, 218), 231, 232, 233],
                      {39: 211, 40: 216}, {39: 210, 40: 217})
        replay_quotes(program, lirc, range(183, 214),
                      {39: 206, 40: 211}, {39: 205, 40: 212})
        replay_quotes(program, lirc, [KEY_SEMICOLON, KEY_APOSTROPHE], {}, {})
    print("PASS: semicolon and apostrophe taps with and without Shift on stock, both legacy layouts, native codes and SSH")
