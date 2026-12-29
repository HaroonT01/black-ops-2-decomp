#!/usr/bin/env python3
"""The game's shaders as the Direct3D 12 renderer rewrites them (enhanced/gfx_dx12/dxbc_records.cpp, P0234) do what they did.

    python tests/d3d12/test_records.py <folder of .dxbc> <folder of the rewritten ones>    on Windows
    python tests/d3d12/test_records.py --listings <old.txt> <new.txt>                      listings made elsewhere

tests/d3d12/records_tool.cpp writes the second folder. Microsoft's disassembler reads both. The rewritten shader's
additions are taken out, checked one by one (which register loads which row of the window), and every reference
through them is put back as the register it stands for: what is left must be the original, instruction by instruction.
A listing is every shader's disassembly in one file, each after a line `==== <name>`.
"""
import ctypes
import re
import sys
from pathlib import Path

LINKS_ROW = 12  # dxbc_records.h


def disassemble(folder):
    dll = ctypes.WinDLL("d3dcompiler_47.dll")
    shaders = {}
    for path in sorted(Path(folder).glob("*.dxbc")):
        code, blob = path.read_bytes(), ctypes.c_void_p()
        result = dll.D3DDisassemble(code, ctypes.c_size_t(len(code)), 0, None, ctypes.byref(blob))
        if result < 0:
            sys.exit(f"{path.name}: Microsoft's disassembler refuses it ({result & 0xFFFFFFFF:08x})")
        methods = ctypes.cast(ctypes.cast(blob, ctypes.POINTER(ctypes.c_void_p))[0], ctypes.POINTER(ctypes.c_void_p))
        address = ctypes.WINFUNCTYPE(ctypes.c_void_p, ctypes.c_void_p)(methods[3])(blob)
        size = ctypes.WINFUNCTYPE(ctypes.c_size_t, ctypes.c_void_p)(methods[4])(blob)
        shaders[path.name] = ctypes.string_at(address, size).rstrip(b"\0").decode("latin-1")
        ctypes.WINFUNCTYPE(ctypes.c_ulong, ctypes.c_void_p)(methods[2])(blob)
    return shaders


def listing(path):
    parts = re.split(r"^==== (.*)$", Path(path).read_text(encoding="latin-1"), flags=re.M)
    return dict(zip([name.strip() for name in parts[1::2]], parts[2::2]))


def split(text):
    """The declarations and the instructions, without the comments (the interfaces' tables are compared by the pipelines made)."""
    lines = [line.strip() for line in text.splitlines()]
    lines = "\n".join(line for line in lines if line and not line.startswith("//")).replace(",\n{", ", {").splitlines()  # (a table of values)
    declarations = [line for line in lines[1:] if line.startswith("dcl_")]
    return lines[0], declarations, [line for line in lines[1:] if not line.startswith("dcl_")]


def check(old, new):
    model, declared, body = split(old)
    changed_model, changed, code = split(new)
    vertex = model == "vs_4_0"
    assert changed_model == ("vs_5_1" if vertex else "ps_5_1"), changed_model
    temps = max([int(line.split()[1]) for line in declared if line.startswith("dcl_temps")] or [0])

    # the declarations: the window, the arrays, the record's number and the temporaries are new
    back = []
    for line in changed:
        if re.fullmatch(r"dcl_constantbuffer CB1\[3:3\]\[4096\], dynamicIndexed, space=0", line) \
                or re.fullmatch(r"dcl_(input|output|input_ps constant) [vo]15\.x", line) or line.startswith("dcl_temps"):
            continue
        line = re.sub(r"CB0\[0:0\]\[(\d+)\], (\w+), space=0", r"CB0[\1], \2", line)
        found = re.search(r" ([ST])(\d+)\[0:(\d+)\]", line)
        if found:
            assert int(found[3]) == (255 if found[1] == "S" else 65535) and line.endswith(f", space={int(found[2]) + 1}"), line
            line = line.replace(found[0], f" {found[1].lower()}{found[2]}")[:-len(f", space={int(found[2]) + 1}")]
        back.append(line)
    plain = lambda lines: sorted(line for line in lines if not line.startswith("dcl_temps") and not re.match(r"dcl_constantbuffer CB[123]\[", line, re.I))
    assert [x.lower() for x in plain(back)] == [x.lower() for x in plain(declared)], "declarations"

    # what the added instructions load
    at, holds = 0, {}
    if vertex:
        assert code[0] == "mov o15.x, v15.x", code[0]
        at = 1
    while at < len(code):
        found = re.fullmatch(r"mov r(\d+)\.x, v15\.x", code[at])
        if found:
            holds[int(found[1])] = "record"
        else:
            found = re.fullmatch(r"mov r(\d+)\.xyzw, CB1\[3\]\[r(\d+)\.(\w) \+ (\d+)\]\.xyzw", code[at])
            if not found or int(found[1]) < temps:
                break
            source = holds[int(found[2])]
            if source == "record":
                assert found[3] == "x" and int(found[4]) == LINKS_ROW, code[at]
                holds[int(found[1])] = "links"
            else:
                assert source == "links" and found[3] == "z" and int(found[4]) < 8, code[at]
                holds[int(found[1])] = int(found[4])
        assert int(found[1]) >= temps, "a temporary of the shader's own is written"
        at += 1

    def constant(found):
        kind, component = holds[int(found[1])], found[2]
        buffer = 3 if (kind, component) == ("record", "x") else {"x" if vertex else "w": 1, "y": 2}[component] if kind == "links" else None
        assert buffer, found[0]
        return f"cb{buffer}[{found[3]}]"

    def register(found):
        number = 4 * (holds[int(found[3])] - (4 if found[1] == "S" else 0)) + "xyzw".index(found[4])
        assert number == int(found[2]) and 0 <= number < 16, found[0]
        return f"{found[1].lower()}{number}{found[5] or ''}"

    result = []
    for line in code[at:]:
        line = re.sub(r"CB1\[3\]\[r(\d+)\.(\w) \+ (\d+)\]", constant, line)
        line = re.sub(r"CB0\[0\]\[([^]]+)\]", r"cb0[\1]", line)
        line = re.sub(r"\b([ST])(\d+)\[r(\d+)\.(\w) \+ 0\](\.\w+)? \{ nonuniform \}", register, line)
        result.append(line)
    assert len(result) == len(body), f"{len(result)} instructions, not {len(body)}"
    for mine, theirs in zip(result, body):
        assert mine == theirs, f"{mine!r}, not {theirs!r}"


def main():
    if len(sys.argv) == 4 and sys.argv[1] == "--listings":
        old, new = listing(sys.argv[2]), listing(sys.argv[3])
    elif len(sys.argv) == 3:
        old, new = disassemble(sys.argv[1]), disassemble(sys.argv[2])
    else:
        sys.exit(__doc__)
    assert old and old.keys() == new.keys(), "not the same shaders"
    wrong = 0
    for name in old:
        try:
            check(old[name], new[name])
        except (AssertionError, KeyError) as e:
            wrong += 1
            if wrong <= 10:
                print(f"{name}: {type(e).__name__} {e}")
    print(f"{len(old) - wrong} of {len(old)} rewritten shaders are the original ones")
    return wrong != 0


if __name__ == "__main__":
    sys.exit(main())
