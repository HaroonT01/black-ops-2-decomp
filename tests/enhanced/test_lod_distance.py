"""P0224 (B1359): how far models keep their detail follows the screen's lines (enhanced/gfx_d3d/r_model_lod.cpp).

R_UpdateLodParms in the original and the enhanced build, on random views: on 720 lines with r_lodDistance 1 every value is
the original's bit for bit; on more lines, or with another r_lodDistance, the origins are the same and the scales and
biases are smaller by exactly that.
"""
import random
import struct

import symbols

BUILDS = ["t6mp_msstore", "t6zm_msstore", "t6sp_msstore"]
PATCH = "P0224"


def check_lod_parms(ctx):
    m, rng = ctx.m, random.Random(0x70D670)
    original, enhanced = ctx.original("Store_UpdateLodParms"), ctx.enhanced("Store_UpdateLodParms")
    data = {symbols.scoped_name(s): va for s, (va, kind) in symbols.table(ctx.build).items() if kind == "data"}
    state = {}
    hooks = ctx.hooks({"_Dvar_RegisterFloat": lambda mu: state["distance"]})
    for case in range(60):
        lines, distance = [(720, 1.0), (480, 1.0), (1440, 1.0), (2160, 2.0), (720, 4.0), (1080, 0.5)][case % 6]
        refdef = bytearray(0x17028)
        struct.pack_into("<2f", refdef, 0x28, rng.uniform(0.2, 1.4), rng.uniform(0.2, 1.4))
        struct.pack_into("<3f", refdef, 0x34, *[rng.uniform(-5000, 5000) for _ in range(3)])
        struct.pack_into("<2f", refdef, 0x16F9C, rng.uniform(1, 4), rng.uniform(1, 4))
        struct.pack_into("<12fI", refdef, 0x16FF4, *[rng.uniform(-5000, 5000) for _ in range(12)], rng.randrange(16))
        before = struct.pack("<28f", *[rng.uniform(0, 3) for _ in range(28)])
        values = [rng.uniform(1, 4), rng.uniform(-1000, 0), rng.uniform(1, 4), rng.uniform(-1000, 0)]
        locked = rng.random() < 0.3
        place = [rng.uniform(-900, 900) for _ in range(3)]

        def setup(w):
            def dvar(kind, value):
                return w.alloc(bytes(0x18) + struct.pack("<I", kind) + bytes(4) + value + bytes(0x40))
            w.ptr(data["store_r_lockPvsInCode"], dvar(1, struct.pack("<I", locked)))
            for name, value in zip(("store_r_lodScaleRigid", "store_r_lodBiasRigid", "store_r_lodScaleSkinned", "store_r_lodBiasSkinned"), values):
                w.ptr(data[name], dvar(2, struct.pack("<f", value)))
            state["distance"] = dvar(2, struct.pack("<f", distance))
            w.write(data["store_lockPvsOrigin"], struct.pack("<3f", *place))
            w.u32(data["vidConfig"] + 12, lines)
        args = [bytes(refdef), before]
        want, got = (m.call(fn, args, "void", setup, hooks) for fn in (original, enhanced))
        assert want[0] is None and got[0] is None, (want[0], got[0])
        want, got = want[1][1], got[1][1]
        if (max(lines, 720), distance) == (720, 1.0):
            assert got == want, (case, struct.unpack("<28f", got), struct.unpack("<28f", want))
            continue
        shrink = 720 / max(lines, 720) / distance
        a, b = struct.unpack("<28f", want), struct.unpack("<28f", got)
        for i in range(28):
            scaled = i in (3, 4, 6, 7, 9, 10, 12, 13)
            assert (abs(b[i] - a[i] * shrink) <= abs(a[i]) * 1e-6 if scaled else want[i * 4:i * 4 + 4] == got[i * 4:i * 4 + 4]), (case, i, a[i], b[i])


CHECKS = [check_lod_parms]
