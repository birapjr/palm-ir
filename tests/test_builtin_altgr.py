"""Opt-in Linux VM replay. Requires rc-loopback, uinput, libzmq.so.5 and free port 5557."""

from contextlib import ExitStack, contextmanager
import ctypes
import fcntl
import os
from pathlib import Path
import select
import socket
import subprocess
import sys
import time

from test_builtin_minus import check_keys, loopback_receiver, mock_keyboard, send, wait_driver_ready
from test_builtin_row import captured_taps, EVIOCGRAB, send_pair


KEY_B, KEY_Y = 48, 21
ALT_PRESSES = [
    [655, 477, 484, 230, 96, 842, 87, 1871, 465],
    [657, 476, 482, 230, 98, 841, 88, 1870, 490],
    [655, 477, 482, 230, 99, 840, 88, 1871, 464],
]
Y_DOWN = [655, 1191, 97, 320, 694, 452, 870, 463, 464]
Y_UP = [656, 1617, 883, 250, 684, 656, 489]
ALT_UP = [656, 491, 469, 1170, 88, 1872, 488]
YEN_CHORD = (ALT_PRESSES, Y_DOWN, Y_UP, ALT_UP)
YEN = b"\xc2\xa5"


@contextmanager
def launcher():
    """Serve the APPLaunch text request with the same libzmq ABI as the driver."""
    lib = ctypes.CDLL("libzmq.so.5", use_errno=True)
    pointer, string = ctypes.c_void_p, ctypes.c_char_p
    integer, size = ctypes.c_int, ctypes.c_size_t
    lib.zmq_ctx_new.argtypes = []
    lib.zmq_ctx_new.restype = pointer
    lib.zmq_ctx_term.argtypes = [pointer]
    lib.zmq_socket.argtypes = [pointer, integer]
    lib.zmq_socket.restype = pointer
    lib.zmq_close.argtypes = [pointer]
    lib.zmq_bind.argtypes = [pointer, string]
    lib.zmq_setsockopt.argtypes = [pointer, integer, pointer, size]
    lib.zmq_send.argtypes = lib.zmq_recv.argtypes = [pointer, pointer, size, integer]

    with ExitStack() as stack:
        context = lib.zmq_ctx_new()
        assert context
        stack.callback(lib.zmq_ctx_term, context)
        sock = lib.zmq_socket(context, 4)  # ZMQ_REP
        assert sock
        stack.callback(lib.zmq_close, sock)
        for option, value in [(17, 0), (27, 1500)]:  # LINGER, RCVTIMEO
            number = integer(value)
            assert lib.zmq_setsockopt(sock, option, ctypes.byref(number), ctypes.sizeof(number)) == 0
        assert lib.zmq_bind(sock, b"tcp://127.0.0.1:5557") == 0, "Test requires an unused port 5557"

        def acknowledge_yen():
            message = ctypes.create_string_buffer(64)
            count = lib.zmq_recv(sock, message, len(message), 0)
            assert count > 0 and message.raw[:count] == b"text " + YEN, (count, message.value)
            assert lib.zmq_send(sock, b"OK text", 7, 0) == 7

        yield acknowledge_yen
        # Every request made during the replay should have been acknowledged.
        message = ctypes.create_string_buffer(64)
        assert lib.zmq_recv(sock, message, len(message), 1) == -1, "Extra text request"


def replay(program, receiver, acknowledge_yen, echo, extra_flags=(), env=None, chord=YEN_CHORD):
    replay_routes(program, receiver, [acknowledge_yen], echo, extra_flags, env, chord)


def replay_routes(program, receiver, routes, echo, extra_flags=(), env=None, chord=YEN_CHORD):
    b = next(tap for tap in captured_taps("palm-bottom-row.tsv") if tap[0] == KEY_B)
    with ExitStack() as stack:
        device = stack.enter_context(open("/dev/uinput", "wb", buffering=0))
        keyboard = mock_keyboard(device, [KEY_B, KEY_Y])
        reader = stack.enter_context(open(keyboard, "rb", buffering=0)).fileno()
        fcntl.ioctl(reader, EVIOCGRAB, 1)
        tx = stack.enter_context(open(receiver, "wb", buffering=0)).fileno()
        flags = ["--ssh"] if echo else []
        proc = stack.enter_context(subprocess.Popen(
            [program, f"--builtin={keyboard}", "--verbose", *flags, *extra_flags, receiver],
            stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.PIPE, env=env))
        try:
            wait_driver_ready(proc)
            presses, y_down, y_up, alt_up = chord
            for acknowledge_yen in routes:
                for press in presses:
                    send(tx, press)
                    time.sleep(0.06)
                send_pair(tx, y_down, y_up)
                if acknowledge_yen:
                    acknowledge_yen()
                else:
                    time.sleep(0.3)  # Let the missing launcher's request time out.
                send(tx, alt_up)
                assert not select.select([reader], [], [], 0.1)[0], "Yen chord leaked a key"
                if echo:
                    assert select.select([proc.stdout], [], [], 1)[0]
                    assert os.read(proc.stdout.fileno(), 16) == YEN

            for code, down, up in [b, (KEY_Y, Y_DOWN, Y_UP)]:
                send_pair(tx, down, up)
                check_keys(reader, (code, 1), (code, 0))
            proc.terminate()
            output, log = proc.communicate(timeout=3)
            assert proc.returncode == 0, log
            if echo:
                assert output == b"by", (output, log)
            assert not select.select([reader], [], [], 0.1)[0], "Extra or stuck key"
        finally:
            if proc.poll() is None:
                proc.kill()


def replay_symbol_row(program, receiver):
    taps = captured_taps("palm-bottom-row.tsv") + captured_taps("palm-qwerty-row.tsv")
    by_code = {code: (down, up) for code, down, up in taps}
    # B C E M N P V X Y Z with the same AltGr held through all ten taps.
    symbols = [(48, "ñ"), (46, "β"), (18, "€"), (50, "¿"), (49, "Ñ"), (25, "£"),
               (47, "¡"), (45, "ç"), (21, "¥"), (44, "µ")]
    with open(receiver, "wb", buffering=0) as tx, subprocess.Popen(
            [program, "--ssh", receiver], stdin=subprocess.DEVNULL,
            stdout=subprocess.PIPE, stderr=subprocess.PIPE) as proc:
        try:
            wait_driver_ready(proc)
            send(tx.fileno(), ALT_PRESSES[0])
            time.sleep(0.06)
            for code, expected in symbols:
                send_pair(tx.fileno(), *by_code[code])
                assert select.select([proc.stdout], [], [], 1)[0], expected
                assert os.read(proc.stdout.fileno(), 16) == expected.encode(), expected
                time.sleep(0.06)
            send(tx.fileno(), ALT_UP)
            time.sleep(0.06)
            proc.terminate()
            output, log = proc.communicate(timeout=3)
            assert proc.returncode == 0 and not output, (output, log)
        finally:
            if proc.poll() is None:
                proc.kill()


@contextmanager
def terminal_peer(*, acknowledge):
    with socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET) as terminal:
        terminal.bind(f"\0palm-ir-terminal.{os.getuid()}")
        terminal.listen(1)
        terminal.settimeout(2)

        def receive():
            conn, _ = terminal.accept()
            with conn:
                conn.settimeout(1)
                assert conn.recv(16) == YEN
                if acknowledge:
                    conn.sendall(b"K")

        yield receive


def check_routing_changes(program, receiver):
    env = dict(os.environ, SUDO_UID=str(os.getuid()))
    with launcher() as app:
        def routes():
            yield app
            with terminal_peer(acknowledge=True) as shell:
                yield shell
            yield app

        replay_routes(program, receiver, routes(), echo=True, env=env)

    # A missing acknowledgment can happen after the shell received the bytes.
    # A simultaneous launcher endpoint must receive no second copy.
    with terminal_peer(acknowledge=False) as drop_ack, launcher():
        replay(program, receiver, drop_ack, echo=True, env=env)


def replay_b_then_altgr(program, receiver, native_altgr):
    taps = captured_taps("palm-b-altgr.tsv")
    right_alt = 100
    assert [code for code, _, _ in taps] == [KEY_B] * 3 + [right_alt] * 3
    with ExitStack() as stack:
        device = stack.enter_context(open("/dev/uinput", "wb", buffering=0))
        keyboard = mock_keyboard(device, [KEY_B, KEY_Y] + ([right_alt] if native_altgr else []))
        reader = stack.enter_context(open(keyboard, "rb", buffering=0)).fileno()
        fcntl.ioctl(reader, EVIOCGRAB, 1)
        tx = stack.enter_context(open(receiver, "wb", buffering=0)).fileno()
        proc = stack.enter_context(subprocess.Popen(
            [program, f"--builtin={keyboard}", "--ssh", "--verbose", receiver],
            stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.PIPE))
        try:
            wait_driver_ready(proc)
            for code, down, up in taps:
                send(tx, down)
                if code == right_alt and native_altgr:
                    check_keys(reader, (right_alt, 1))
                else:
                    assert not select.select([reader], [], [], 0.06)[0]
                send(tx, up)
                if code == KEY_B:
                    check_keys(reader, (KEY_B, 1), (KEY_B, 0))
                elif native_altgr:
                    check_keys(reader, (right_alt, 0))
                else:
                    assert not select.select([reader], [], [], 0.06)[0]
            # A plain Y also verifies that the 331 us AltGr release cleared the modifier.
            _, down, up = taps[4]
            send_pair(tx, down, up)
            if native_altgr:
                check_keys(reader, (right_alt, 1), (right_alt, 0))
            time.sleep(0.06)
            send_pair(tx, Y_DOWN, Y_UP)
            check_keys(reader, (KEY_Y, 1), (KEY_Y, 0))
            proc.terminate()
            output, log = proc.communicate(timeout=3)
            assert proc.returncode == 0 and output == b"bbby", (output, log)
            if not native_altgr:
                assert log.count(b"Palm AltGr held for symbol input.") == 4, log
                assert log.count(b"Palm AltGr released.") == 4, log
        finally:
            if proc.poll() is None:
                proc.kill()


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit("usage: python3 tests/test_builtin_altgr.py ./build/palm-ir")
    with ExitStack() as cleanup:
        program = Path(sys.argv[1]).resolve(strict=True)
        receiver = loopback_receiver(cleanup)
        with launcher() as acknowledge:
            replay(program, receiver, acknowledge, echo=True)
            replay(program, receiver, acknowledge, echo=False)
            # Forcing the screen shell keeps delivery scoped there if it is closed.
            replay(program, receiver, None, echo=True, extra_flags=("--terminal-symbols",))
        check_routing_changes(program, receiver)
        replay(program, receiver, None, echo=True)
        replay_symbol_row(program, receiver)
        for native_altgr in (False, True):
            replay_b_then_altgr(program, receiver, native_altgr)
    print("PASS: captured AltGr+Y sent one yen per chord to APPLaunch and UTF-8 to SSH; "
          "all ten direct AltGr symbols reached SSH and ordinary B and Y worked after release")
