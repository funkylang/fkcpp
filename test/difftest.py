#!/usr/bin/env python3
"""Differential test: pyterm WordWrapEditor vs C++ port (difftest_editor).

Feeds identical operation sequences to both, compares full state (text,
cursor, all visual lines) after every single op.
Exit 0 = identical on all cases, exit 1 = first mismatch printed with context.
"""
import random
import subprocess
import sys
import os

sys.path.insert(0, os.path.expanduser("~/workspace/pyterm/repo"))
from pyterm.keys import Key  # noqa: E402
from pyterm import word_wrap_editor as wwe  # noqa: E402

CPP_BIN = sys.argv[1] if len(sys.argv) > 1 else "build/difftest_editor"


def esc(s):
    out = []
    for c in s:
        cp = ord(c)
        if c == " ":
            out.append("_")
        elif 0x20 <= cp <= 0x7E and c != "\\":
            out.append(c)
        else:
            out.append("\\x%04X" % cp)
    return "".join(out)


def unesc(s):
    out = []
    i = 0
    while i < len(s):
        if s[i] == "\\" and i + 5 < len(s) and s[i + 1] == "x":
            out.append(chr(int(s[i + 2:i + 6], 16)))
            i += 6
        elif s[i] == "_":
            out.append(" ")
            i += 1
        else:
            out.append(s[i])
            i += 1
    return "".join(out)


class CppEditor:
    def __init__(self, width):
        self.proc = subprocess.Popen(
            [CPP_BIN, str(width)], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
            text=True, bufsize=1)

    def send(self, line):
        self.proc.stdin.write(line + "\n")
        self.proc.stdin.flush()
        state = {}
        while True:
            raw = self.proc.stdout.readline().rstrip("\n")
            if not raw:
                continue
            if raw.startswith("STEP "):
                state["step"] = int(raw.split()[1])
            elif raw.startswith("TEXT "):
                state["text"] = unesc(raw[5:])
            elif raw.startswith("CURSOR "):
                _, x, y = raw.split()
                state["cursor"] = (int(x), int(y))
            elif raw.startswith("LINE "):
                body = raw[5:]
                flag = body.rsplit(" ", 1)[1]
                state.setdefault("lines", []).append(
                    (unesc(body[:-2]), flag == "1"))
            elif raw == "END":
                return state

    def close(self):
        try:
            self.proc.stdin.close()
            self.proc.wait(timeout=5)
        except Exception as e:
            print(f"(cleanup: {e})", file=sys.stderr)


CPP_OP = {
    "ret": "N", "bksp": "B", "del": "D", "left": "L", "right": "R",
    "up": "U", "down": "K", "home": "H", "end": "E",
    "cbs": "XB", "cdel": "XD", "ck": "XK",
}

OP_PY = {
    "ret": lambda ed: ed.handle_key(Key.RETURN),
    "bksp": lambda ed: ed.handle_key(Key.BACKSPACE),
    "del": lambda ed: ed.handle_key(Key.DELETE),
    "left": lambda ed: ed.handle_key(Key.CURSOR_LEFT),
    "right": lambda ed: ed.handle_key(Key.CURSOR_RIGHT),
    "up": lambda ed: ed.handle_key(Key.CURSOR_UP),
    "down": lambda ed: ed.handle_key(Key.CURSOR_DOWN),
    "home": lambda ed: ed.handle_key(Key.HOME),
    "end": lambda ed: ed.handle_key(Key.END),
    "cbs": lambda ed: ed.handle_key(Key.CTRL_BACKSPACE),
    "cdel": lambda ed: ed.handle_key(Key.CTRL_DELETE),
    "ck": lambda ed: ed.handle_key(Key.CTRL_K),
}


def run_case(case_name, width, ops):
    cpp = CppEditor(width)
    pyed = wwe.WordWrapEditor(max_width=width)
    try:
        for step_no, (kind, value) in enumerate(ops, 1):
            if kind == "char":
                cpp_state = cpp.send("C %X" % ord(value))
                pyed.handle_key(value)
            elif kind == "set":
                # C++ set_text replaces the whole document; mirror that.
                cpp_state = cpp.send("S %s" % esc(value))
                pyed.lines.clear()
                for para in value.split("\n"):
                    segs = wwe.break_into_lines(para, width)
                    pyed.lines.extend(wwe.Line(s, is_continuation=(i > 0))
                                      for i, s in enumerate(segs))
                if not pyed.lines:
                    pyed.lines.append(wwe.Line("", is_continuation=False))
                last = pyed.lines[-1]
                pyed.cursor_y = len(pyed.lines) - 1
                pyed.cursor_x = wwe.width_of(last.text)
            else:
                cpp_state = cpp.send(CPP_OP[kind])
                OP_PY[kind](pyed)

            py_state = {
                "text": pyed.text,
                "cursor": (pyed.cursor_x, pyed.cursor_y),
                "lines": [(l.text, l.is_continuation_line) for l in pyed.lines],
            }
            for field in ("text", "cursor", "lines"):
                if cpp_state.get(field) != py_state[field]:
                    print(f"MISMATCH in {case_name} at op {step_no} ({kind!r}, {value!r}):")
                    print(f"  field:   {field}")
                    print(f"  C++:     {cpp_state.get(field)!r}")
                    print(f"  Python:  {py_state[field]!r}")
                    print("  recent ops:", [f"{k}{repr(v) if v is not None else ''}" for k, v in ops[max(0, step_no - 8):step_no]])
                    print(f"  context text: {py_state['text'][:120]!r}")
                    return False
        print(f"CASE {case_name}: OK ({len(ops)} ops, width={width})")
        return True
    finally:
        cpp.close()


# ---------------------------------------------------------------------------
# Case 1: the reported bug — type a long line across wraps, then edit.
# ---------------------------------------------------------------------------
def scenario_typing_long_line():
    s = "Hello world this is a very long message indeed for wrapping"
    ops = [("char", ch) for ch in s]
    for _ in range(5):
        ops.append(("left", None))
    for _ in range(3):
        ops.append(("right", None))
    ops += [("up", None), ("down", None)]
    for _ in range(2):
        ops.append(("left", None))
    ops += [("bksp", None), ("char", "X"), ("char", "Y"), ("del", None)]
    return 20, ops


# ---------------------------------------------------------------------------
# Case 2: newlines interacting with soft wraps.
# ---------------------------------------------------------------------------
def scenario_newlines_and_wraps():
    ops = [("char", ch) for ch in "First paragraph with enough text to wrap nicely"]
    ops.append(("ret", None))
    ops += [("char", ch) for ch in "Second para short"]
    ops.append(("ret", None))
    ops.append(("up", None))
    for _ in range(40):
        ops.append(("right", None))   # floats past end, then onto soft breaks
    ops.append(("ret", None))          # RETURN while on a soft break
    ops += [("cbs", None), ("cdel", None)]
    for _ in range(6):
        ops.append(("left", None))
    ops.append(("ck", None))
    return 25, ops


# ---------------------------------------------------------------------------
# Case 3: fuzz.
# ---------------------------------------------------------------------------
def scenario_fuzz(n=400, seed=1234):
    rng = random.Random(seed)
    alphabet = "abcdefghij xyzABCD" + "\u4f60\u597d"  # ascii + CJK doubles
    ops = []
    for _ in range(n):
        r = rng.random()
        if r < 0.55:
            ops.append(("char", rng.choice(alphabet)))
        elif r < 0.62:
            ops.append(("ret", None))
        elif r < 0.75:
            ops.append(("bksp", None))
        elif r < 0.80:
            ops.append(("del", None))
        elif r < 0.86:
            ops.append(("left", None))
        elif r < 0.92:
            ops.append(("right", None))
        elif r < 0.95:
            ops.append(("up" if rng.random() < 0.5 else "down", None))
        elif r < 0.97:
            ops.append(("home" if rng.random() < 0.5 else "end", None))
        elif r < 0.985:
            ops.append(("cbs", None))
        elif r < 0.995:
            ops.append(("cdel", None))
        else:
            ops.append(("ck", None))
    return rng.randint(10, 60), ops


# ---------------------------------------------------------------------------
# Case 4: mid-line edits after wrapping (the exact failure mode).
# ---------------------------------------------------------------------------
def scenario_mid_line_edits():
    # Fill past the wrap point, then go BACK into the first physical line and
    # type — with the old bug this corrupted the second physical line.
    ops = [("char", ch) for ch in "abcdefghij klmno"]  # width 12 -> wraps after "abcdefghij"
    for _ in range(5):
        ops.append(("left", None))    # back into line 1
    ops += [("char", ch) for ch in "QQ"]
    ops.append(("bksp", None))
    for _ in range(3):
        ops.append(("right", None))   # across the soft break
    ops += [("char", ch) for ch in "ZZZZZZZZZZ"]  # force more wrapping
    return 12, ops


def main():
    ok = True
    for name, fn in [
        ("typing-long-line (reported bug)", scenario_typing_long_line),
        ("mid-line-edits-after-wrap (reported bug mode)", scenario_mid_line_edits),
        ("newlines-and-wraps", scenario_newlines_and_wraps),
        ("fuzz-400", scenario_fuzz),
    ]:
        width, ops = fn()
        if not run_case(name, width, ops):
            ok = False
            break
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
