"""Replay the captured Tab-through-backslash row on Linux rc-loopback and uinput."""

from contextlib import ExitStack
from pathlib import Path
import select
import subprocess
import sys

from test_builtin_minus import check_keys, loopback_receiver, mock_keyboard, send, wait_driver_ready
from test_builtin_row import captured_taps, check_row, send_pair


def check_joined_backslash_row(tx, reader, plain):
    fixture = Path(__file__).with_name("palm-qwerty-joined.mode2")
    records = []
    current = []
    for line in fixture.read_text().splitlines():
        if line.startswith("#"):
            continue
        kind, duration = line.split()
        if kind == "timeout":
            records.append(current)
            current = []
        else:
            assert kind == ("pulse" if len(current) % 2 == 0 else "space")
            current.append(int(duration))
    assert not current and len(records) == 25 and records[-1][9] == 9035
    for code, down, up in zip(range(16, 28), records[:-1:2], records[1:-1:2]):
        send_pair(tx, down, up)
        target = plain.get(code, code)
        check_keys(reader, (target, 1), (target, 0))
    # One write preserves the space inside the final pair as seen by LIRC.
    send(tx, records[-1])
    target = plain.get(43, 43)
    check_keys(reader, (target, 1), (target, 0))


def replay_qwerty(program, lirc, symbol_codes, plain, shifted):
    taps = captured_taps("palm-qwerty-row.tsv")
    # Also expose K (37) and X (45), which share a press pattern.
    capabilities = set(range(15, 26)) | {37, 45, *symbol_codes}
    with ExitStack() as stack:
        device = stack.enter_context(open("/dev/uinput", "wb", buffering=0))
        keyboard = mock_keyboard(device, capabilities)
        reader = stack.enter_context(open(keyboard, "rb", buffering=0)).fileno()
        tx = stack.enter_context(open(lirc, "wb", buffering=0)).fileno()
        proc = stack.enter_context(subprocess.Popen(
            [program, f"--builtin={keyboard}", "--ssh", lirc], stdin=subprocess.DEVNULL,
            stdout=subprocess.PIPE, stderr=subprocess.PIPE))
        try:
            wait_driver_ready(proc)
            check_row(tx, reader, taps, plain, shifted)
            # The repeat capture starts with a release from before the recording.
            send(tx, [655, 478, 277, 1167, 554, 1616, 486])
            assert not select.select([reader], [], [], 0.1)[0], "Orphan U release typed a key"
            for code, down, up in captured_taps("palm-repeat-u.tsv"):
                send(tx, down)
                check_keys(reader, (code, 1))
                send(tx, up)
                check_keys(reader, (code, 0))
            for fixture in ("palm-repeat-yiop.tsv", "palm-repeat-k.tsv"):
                for code, down, up in captured_taps(fixture):
                    send_pair(tx, down, up)
                    check_keys(reader, (code, 1), (code, 0))
            check_joined_backslash_row(tx, reader, plain)
            proc.terminate()
            output, log = proc.communicate(timeout=3)
            expected = (b"\tqwertyuiop[]\\\x1b[ZQWERTYUIOP{}|uuuuuuyyyiiioooppp"
                        + b"k" * 8 + b"qwertyuiop[]\\")
            assert proc.returncode == 0 and output == expected, (output, log)
            assert not select.select([reader], [], [], 0.1)[0], "Extra or stuck key"
        finally:
            if proc.poll() is None:
                proc.kill()


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit("usage: python3 tests/test_builtin_qwerty.py ./build/palm-ir")
    program = Path(sys.argv[1]).resolve(strict=True)
    keymap = Path("/usr/share/keymaps/tca8418_keypad_m5stack_keymap.map")
    if keymap.exists():
        sys.exit("Run this factory-default test in a VM without an installed Cardputer keymap")
    with ExitStack() as cleanup:
        lirc = loopback_receiver(cleanup)
        # Current firmware advertises 26, 27 and 43 for !, @ and ^.
        replay_qwerty(program, lirc, [26, 27, 43, 71, 74, 75, 76, 77, 86, 89],
                      {26: 74, 27: 75, 43: 86}, {26: 76, 27: 77, 43: 89})
        for bar in (233, 203):
            replay_qwerty(program, lirc, [196, 198, 199, 200, 201, 202, bar],
                          {26: 201, 27: 202, 43: 198}, {26: 199, 27: 200, 43: bar})
    print("PASS: QWERTY row, repeats including eight K taps, and joined backslash on all three layouts and SSH")
