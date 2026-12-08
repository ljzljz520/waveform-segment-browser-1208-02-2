#!/usr/bin/env python3
"""TUI smoke test: run `wavebrowse` under a pty, drive it with keys and a
mouse drag to the segment junction, verify the junction readout appears,
then quit. Exits non-zero on failure."""
import os
import pty
import re
import select
import signal
import sys
import time

BIN = os.path.join(os.path.dirname(__file__), "..", "wavebrowse")


def read_all(fd, timeout=1.5):
    out = b""
    end = time.time() + timeout
    while time.time() < end:
        r, _, _ = select.select([fd], [], [], 0.1)
        if r:
            try:
                chunk = os.read(fd, 65536)
            except OSError:
                break
            if not chunk:
                break
            out += chunk
    return out


def main():
    pid, fd = pty.fork()
    if pid == 0:
        os.environ["TERM"] = "xterm-256color"
        os.execv(BIN, [BIN])
        os._exit(127)

    try:
        # set a usable window size
        import fcntl
        import struct
        import termios
        fcntl.ioctl(fd, termios.TIOCSWINSZ, struct.pack("HHHH", 30, 110, 0, 0))

        banner = read_all(fd, 1.5)
        text = banner.decode("utf-8", "replace")
        assert "波形浏览器" in text, "title bar missing"
        assert "段 1/2" in text, "segment indicator missing: %r" % text[-400:]

        # 'n' jumps to the junction -> junction readout with both segments
        os.write(fd, b"n")
        text = read_all(fd, 1.0).decode("utf-8", "replace")
        assert "两段交界处" in text, "junction readout missing"
        assert "点数=341" in text, "left segment count missing"
        assert "点数=233" in text, "right segment count missing"
        assert "结束=2025-01-01T00:00:00.008500000Z" in text, "left end time"
        assert "结束=2025-01-01T00:00:00.014325000Z" in text, "right end time"

        # mouse drag: press near the left edge and drag rightwards across
        # the waveform area; the cursor must follow (position changes)
        os.write(fd, b"\x1b[<0;5;5M")   # press at col 5, row 5
        os.write(fd, b"\x1b[<32;40;5M") # drag to col 40
        os.write(fd, b"\x1b[<0;40;5m")  # release
        text = read_all(fd, 1.0).decode("utf-8", "replace")
        m = re.search(r"位置 (\d+)/574", text)
        assert m, "position readout missing after drag"
        assert int(m.group(1)) > 0, "cursor did not move on drag"

        # playback: space starts, must auto-pause at the junction (341)
        os.write(fd, b"0")              # fit all
        os.write(fd, b"\x1b[H")         # home
        os.write(fd, b" ")              # play
        text = ""
        end = time.time() + 8.0
        while time.time() < end and "两段交界处" not in text:
            text += read_all(fd, 0.5).decode("utf-8", "replace")
        assert "两段交界处" in text, "playback did not pause at junction"
        assert "位置 341/574" in text, "playhead not at junction"

        # alarm panel: channel/limit prompts, arm, audition, rehearsal
        text = read_all(fd, 0.5).decode("utf-8", "replace")
        assert "报警[" in text, "alarm status missing in title bar"
        assert "未布防" in text, "built-in tape must start disarmed"

        os.write(fd, b"c3\r")           # set channel 3 via prompt
        text = read_all(fd, 0.5).decode("utf-8", "replace")
        assert "通道=3" in text, "channel prompt not applied"

        os.write(fd, b"l1.5\r")         # set limit via prompt
        text = read_all(fd, 0.5).decode("utf-8", "replace")
        assert "限值=1.5" in text, "limit prompt not applied"

        os.write(fd, b"b")              # audition: exactly one BEL
        after = read_all(fd, 0.5)
        assert after.count(b"\x07") == 1, "audition must ring exactly once"

        os.write(fd, b"a")              # arm live
        text = read_all(fd, 0.5).decode("utf-8", "replace")
        assert "现场布防" in text, "arm did not switch to live mode"
        os.write(fd, b"a")              # disarm
        text = read_all(fd, 0.5).decode("utf-8", "replace")
        assert "未布防" in text, "disarm failed"

        os.write(fd, b"r")              # silent rehearsal of the old tape
        text = read_all(fd, 1.0).decode("utf-8", "replace")
        assert "排练" in text, "rehearsal receipt/status missing"

        os.write(fd, b"q")
        read_all(fd, 0.5)
        _, status = os.waitpid(pid, 0)
        assert os.waitstatus_to_exitcode(status) == 0, "exit code != 0"
        print("tui_smoke: PASS")
        return 0
    except AssertionError as e:
        print("tui_smoke: FAIL:", e)
        return 1
    finally:
        try:
            os.kill(pid, signal.SIGTERM)
            os.waitpid(pid, 0)
        except OSError:
            pass
        os.close(fd)


if __name__ == "__main__":
    sys.exit(main())
