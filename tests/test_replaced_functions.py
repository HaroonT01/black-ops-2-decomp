"""A src/ function with an enhanced/ replacement is never built into its callers (tools/build_recon.py, keep_replaceable;
P0230): the optimizer once inlined the Store's empty Con_DrawSolidConsole into Con_DrawConsole, and the console was
never drawn.

    python tests/test_replaced_functions.py        (needs clang++ with the Windows x64 target)
"""
import re
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import build_recon  # noqa: E402

SOURCE = """
extern int drawn;
void Replaced() {}
int Constant() { return 3; }
int Kept() { return 4; }
int Caller() { Replaced(); return Constant() + Kept(); }
"""
REPLACED = {"?Replaced@@YAXXZ", "?Constant@@YAHXZ"}


def body(asm, name):
    return re.search(rf'^"{re.escape(name)}":(.*?)\.seh_endproc|^"{re.escape(name)}":(.*?)^\s*retq', asm, re.S | re.M).group(0)


def test_replacements_are_called(tmp_path):
    source = tmp_path / "unit.cpp"
    source.write_text(SOURCE)
    flags = ["-O2", "-ffunction-sections"]
    build_recon.compile_unit(source, tmp_path / "plain.obj", "x64", flags)
    build_recon.compile_unit(source, tmp_path / "kept.obj", "x64", flags, REPLACED)
    plain, kept = ((tmp_path / f"{n}.s").read_text() for n in ("plain", "kept"))
    assert "Replaced" not in body(plain, "?Caller@@YAHXZ")  # what happens without it
    caller = body(kept, "?Caller@@YAHXZ")
    assert "?Replaced@@YAXXZ" in caller and "?Constant@@YAHXZ" in caller
    assert "?Kept@@YAHXZ" not in caller  # the rest is optimized as before
    sections = [re.findall(r"^\s*\.section\s+\.text.*$", text, re.M) for text in (plain, kept)]
    assert sections[0] == sections[1]  # and linked as before


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as folder:
        test_replacements_are_called(Path(folder))
    print("replaced functions are called, not inlined")
