"""Opt-in root/Linux VM replay using the screen shell, SSH driver and rc-loopback."""

from contextlib import ExitStack
import fcntl
import os
from pathlib import Path
import pwd
import select
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import termios
import time

from test_builtin_altgr import YEN, replay
from test_builtin_minus import loopback_receiver


# Two AltGr+Y chords from the APPLaunch timeout report. The first includes
# a repeated AltGr press, and the second releases with a 130 us pulse.
TIMEOUT_CHORDS = [
    ([[657, 477, 482, 230, 97, 842, 88, 1869, 491],
      [656, 477, 483, 229, 98, 841, 88, 1868, 492]],
     [655, 1192, 98, 320, 694, 452, 869, 464, 464],
     [659, 1619, 881, 249, 684, 657, 486],
     [656, 478, 483, 1169, 88, 1873, 487]),
    ([[654, 478, 482, 230, 98, 841, 88, 1870, 489]],
     [654, 1193, 97, 319, 695, 451, 871, 461, 463],
     [659, 1616, 332, 175, 343, 281, 682, 660, 485],
     [655, 478, 480, 1171, 130, 1833, 461]),
]


def wait_file(path, expected):
    end = time.monotonic() + 3
    while time.monotonic() < end:
        if path.exists() and path.read_bytes() == expected:
            return
        time.sleep(0.02)
    raise AssertionError(f"Shell did not write {expected!r} to {path.name}")


def wait_output(master, expected):
    end = time.monotonic() + 3
    output = bytearray()
    while expected not in output:
        timeout = max(0, end - time.monotonic())
        assert select.select([master], [], [], timeout)[0], (expected, output)
        output.extend(os.read(master, 16384))


def screen_replay(program, receiver):
    account = pwd.getpwnam("nobody")
    with ExitStack() as stack:
        work = Path(stack.enter_context(tempfile.TemporaryDirectory()))
        # VM staging directories may only be traversable by the build account.
        session_program = work / "palm-ir"
        shutil.copy(program, session_program)
        os.chown(work, account.pw_uid, account.pw_gid)
        master, slave = os.openpty()
        stack.callback(os.close, master)
        stack.callback(os.close, slave)
        os.fchown(slave, account.pw_uid, account.pw_gid)
        fcntl.ioctl(slave, termios.TIOCSWINSZ, struct.pack("HHHH", 24, 80, 0, 0))
        settings = termios.tcgetattr(slave)

        def claim_tty():
            os.setsid()
            fcntl.ioctl(0, termios.TIOCSCTTY, 0)

        session = stack.enter_context(subprocess.Popen(
            [session_program, "--terminal"], cwd=work, stdin=slave, stdout=slave, stderr=slave,
            user=account.pw_uid, group=account.pw_gid, extra_groups=[], preexec_fn=claim_tty,
            env={"PATH": os.defpath, "SHELL": "/bin/sh", "HOME": str(work), "TERM": "vt100",
                 "PS1": "palm-ready> ", "LC_ALL": "C"}))
        try:
            wait_output(master, b"palm-ready>")
            os.write(master, b"printf ready > ready; IFS= read -r line; printf %s \"$line\" > typed\r")
            wait_file(work / "ready", b"ready")
            os.write(master, b"before")
            wait_output(master, b"before")

            def expect_yen():
                wait_output(master, YEN)

            bridge_env = dict(os.environ, SUDO_UID=str(account.pw_uid),
                              SUDO_GID=str(account.pw_gid), SUDO_USER=account.pw_name)
            replay(program, receiver, expect_yen, echo=False, env=bridge_env, chord=TIMEOUT_CHORDS[0])
            replay(program, receiver, expect_yen, echo=True, env=bridge_env, chord=TIMEOUT_CHORDS[1])
            replay(program, receiver, expect_yen, echo=True,
                   extra_flags=("--terminal-symbols",), env=bridge_env)
            os.write(master, b"after\r")
            wait_file(work / "typed", b"before" + YEN * 3 + b"after")

            os.write(master, b"printf yes > started; sleep 20\r")
            wait_file(work / "started", b"yes")
            time.sleep(0.1)
            while select.select([master], [], [], 0)[0]:
                os.read(master, 16384)
            os.write(master, b"\x03")
            wait_output(master, b"palm-ready>")
            os.write(master, b"printf alive > after_interrupt; exit 0\r")
            wait_file(work / "after_interrupt", b"alive")
            assert session.wait(timeout=3) == 0
            assert termios.tcgetattr(slave) == settings, "Screen terminal settings not restored"
        finally:
            if session.poll() is None:
                session.kill()


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit("usage: python3 tests/test_terminal_altgr.py ./build/palm-ir")
    # Even a probe would establish a TCP connection here before sending a
    # ZeroMQ request. Run this test in an isolated VM/network namespace.
    with ExitStack() as cleanup, socket.socket() as launcher_probe:
        launcher_probe.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        launcher_probe.bind(("127.0.0.1", 5557))
        launcher_probe.listen()
        screen_replay(Path(sys.argv[1]).resolve(strict=True), loopback_receiver(cleanup))
        assert not select.select([launcher_probe], [], [], 0)[0], "Open shell contacted APPLaunch"
    print("PASS: screen shell received exactly three ¥ with default and explicit routing, SSH received ¥ and by, "
          "ordinary keys went through evdev, Ctrl+C interrupted sleep, and terminal settings restored")
