"""P0225 (B1361): automatic texture quality is full size whatever DirectDraw says (enhanced/gfx_d3d/r_picmip.cpp).

With r_picmip_manual on, the three levels are the original's. On automatic they are 0, or the original's 3 with less than
2560 MB of system memory, and the dvars are told. The original's answer by what DirectDraw says of the card is the control.
"""
import struct

import symbols

BUILDS = ["t6mp_msstore", "t6zm_msstore", "t6sp_msstore"]
PATCH = "P0225"
LEVELS = ("store_imagePicmip", "store_imagePicmipBump", "store_imagePicmipSpec")
DVARS = ("store_r_picmip", "store_r_picmip_bump", "store_r_picmip_spec")


def run(ctx, fn, manual, memory, card, levels=(0, 0, 0)):
    """The levels one run leaves and the dvars it sets, {name: value}."""
    data = {symbols.scoped_name(s): va for s, (va, kind) in symbols.table(ctx.build).items() if kind == "data"}
    made, sets = {}, {}

    def setup(w):
        def dvar(name, kind, value):
            made[name] = w.alloc(bytes(0x18) + struct.pack("<I", kind) + bytes(4) + struct.pack("<i", value) + bytes(0x40))
            w.ptr(data[name], made[name])
        dvar("store_r_picmip_manual", 1, manual)
        dvar("store_sys_sysMB", 6, memory)
        for name, value in zip(DVARS, levels):
            dvar(name, 6, value)
        for name in LEVELS:
            w.u32(data[name], 77)

    from unicorn.x86_const import UC_X86_REG_EAX, UC_X86_REG_RCX, UC_X86_REG_RDX

    def set_dvar(mu):
        name = next(n for n, p in made.items() if p == mu.reg_read(UC_X86_REG_RCX))
        sets[name] = mu.reg_read(UC_X86_REG_RDX) & 0xFFFFFFFF
        return 0
    ctx.imports({"ddraw.dll!DirectDrawCreateEx": (lambda m, mu: mu.reg_write(UC_X86_REG_EAX, 0x80004005), 4), "ddraw.dll!DirectDrawEnumerateExA": (lambda m, mu: None, 3)})
    hooks = ctx.hooks({"Dvar_SetIntFromSource": set_dvar, "R_GetDirectDrawTotalVidMem": lambda mu: card << 20})
    got = ctx.m.call(fn, [], "void", setup, hooks)
    assert not isinstance(got[0], str), got[0]
    after = tuple(struct.unpack("<i", b"".join(got[2].get(data[n] + k, b"\x4d\0\0\0"[k:k + 1]) for k in range(4)))[0] for n in LEVELS)
    return after, sets


def check_picmip(ctx):
    original, enhanced = ctx.original("Store_SetPicmip"), ctx.enhanced("Store_SetPicmip")
    for levels in ((0, 0, 0), (1, 2, 3), (3, 0, 1)):
        want = run(ctx, original, 1, 8192, 0, levels)
        assert want == (levels, {}) and run(ctx, enhanced, 1, 8192, 0, levels) == want, (levels, want)
    lowered = {0: (1, 1, 1), 256: (1, 1, 1), 512: (0, 1, 1), 1024: (0, 0, 0)}
    for card, seen in lowered.items():
        for memory in (1024, 2559, 2560, 65536):
            want = seen if memory >= 2560 else (3, 3, 3)
            assert run(ctx, original, 0, memory, card) == (want, dict(zip(DVARS, want))), (card, memory)
            want = (0, 0, 0) if memory >= 2560 else (3, 3, 3)
            assert run(ctx, enhanced, 0, memory, card) == (want, dict(zip(DVARS, want))), (card, memory)


CHECKS = [check_picmip]
