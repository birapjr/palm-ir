"""Replay captured Palm arrows through Linux evdev and the SSH text stream."""

from contextlib import ExitStack
import fcntl
from pathlib import Path
import select
import struct
import subprocess
import sys
import tempfile

from test_builtin_escape import check_vi
from test_builtin_minus import check_keys, loopback_receiver, mock_keyboard, send, wait_driver_ready
from test_builtin_row import captured_taps, EVIOCGRAB, send_pair


UP = (103, b"\x1b[A")
DOWN = (108, b"\x1b[B")
ARROWS = [(105, b"\x1b[D"), DOWN, (106, b"\x1b[C"), UP]


def replay_arrows(program, lirc, taps, expected, profile=None):
    assert [code for code, _, _ in taps] == [code for code, _ in expected]
    with ExitStack() as stack:
        device = stack.enter_context(open("/dev/uinput", "wb", buffering=0))
        # Advertise 8, R, Y and V too, so any mistaken key reaches the reader.
        keyboard = mock_keyboard(device, {code for code, _ in ARROWS} | {9, 19, 21, 47})
        reader = stack.enter_context(open(keyboard, "rb", buffering=0)).fileno()
        fcntl.ioctl(reader, EVIOCGRAB, 1)
        tx = stack.enter_context(open(lirc, "wb", buffering=0)).fileno()
        profile_args = ["--profile", profile] if profile else []
        proc = stack.enter_context(subprocess.Popen(
            [program, f"--builtin={keyboard}", "--ssh", "--verbose", *profile_args, lirc],
            stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.PIPE))
        try:
            wait_driver_ready(proc)
            for code, down, up in taps:
                if profile:
                    # Every calibrated replay here uses the shared Up/V press.
                    send(tx, down)
                    assert not select.select([reader], [], [], 0.08)[0], "Shared press emitted a key"
                    send(tx, up)
                else:
                    send_pair(tx, down, up)
                check_keys(reader, (code, 1), (code, 0))
            proc.terminate()
            output, log = proc.communicate(timeout=3)
            assert proc.returncode == 0 and output == b"".join(seq for _, seq in expected), (output, log)
            assert not select.select([reader], [], [], 0.1)[0], "Extra key at shutdown"
            return output
        finally:
            if proc.poll() is None:
                proc.kill()


def check_calibrated_arrows(program, receiver, up):
    v = captured_taps("palm-repeat-v.tsv")[6]
    with tempfile.TemporaryDirectory() as directory:
        profile = Path(directory) / "palm.keys"
        for trained in ({0x28: up}, {0x2a: v}, {0x28: up, 0x2a: v}):
            # One measured make and break per trained key, in PIR v1 format.
            groups = [b"\x00"] * 256
            for scan, (_, down, release) in trained.items():
                for raw, frame in ((scan, down), (scan | 0x80, release)):
                    groups[raw] = struct.pack(f"<BB{len(frame)}H", 1, len(frame), *frame)
            profile.write_bytes(b"PIR\x01" + b"".join(groups))
            replay_arrows(program, receiver, [up, v, up, v], [UP, (47, b"v")] * 2, profile)


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit("usage: python3 tests/test_builtin_arrows.py ./build/palm-ir")
    with ExitStack() as cleanup:
        program = Path(sys.argv[1]).resolve(strict=True)
        receiver = loopback_receiver(cleanup)
        output = replay_arrows(program, receiver, captured_taps("palm-arrows.tsv"), ARROWS)
        taps = captured_taps("palm-repeat-up-down.tsv")
        vertical = replay_arrows(program, receiver, taps, [UP] * 8 + [DOWN] * 12)
        check_calibrated_arrows(program, receiver, taps[0])
        print("PASS: Up-only, V-only and combined calibrations resolved the shared make on release")
    # Start on 'f'. Mark each destination because the four moves form a loop.
    commands = bytearray(b"1G0jl")
    for (_, sequence), marker in zip(ARROWS, b"LDRU"):
        move, output = output[:len(sequence)], output[len(sequence):]
        commands.extend(move + b"r")
        commands.append(marker)
    check_vi(bytes(commands), b"abcd\nLUgh\nDRkl\n", initial=b"abcd\nefgh\nijkl\n")
    print("PASS: Left, Down, Right and Up produced four Linux taps and moved the vi cursor to all four cells")

    # Start on row 10. Mark upward destinations in column 1 and downward ones
    # in column 2 so revisiting a row preserves evidence of both moves.
    commands = bytearray(b"10G0")
    for i in range(20):
        if i == 8:
            commands.extend(b"l")
        commands.extend(vertical[3 * i:3 * i + 3])
        commands.extend(b"rU" if i < 8 else b"rD")
    expected = b"--\nU-\n" + b"UD\n" * 7 + b"-D\n" * 5 + b"--\n"
    check_vi(bytes(commands), expected, initial=b"--\n" * 15)
    print("PASS: eight Up and twelve Down taps emitted their Linux events and moved vi to all 20 destinations")
