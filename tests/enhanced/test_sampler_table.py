"""P0115 (B0117): a sampler's filter comes from inside the table (Store MP, Direct3D). P0225 (B1360): Medium quality has
High's filters, and both take 16 samples along a slant."""
import struct

import faithful_cases as F
import test_r_state as rs

BUILDS = ["t6mp_msstore"]
PATCH = "P0225"
NAME = "R_HW_ForceSamplerState"
LAST = 0x95  # the table's last entry


def desc_of(ctx, fn, quality, state):
    got = ctx.m.call(fn, [0x320A0040, 3, state], "void", rs.sampler_setup(False, quality, 0))
    made = [x for x in got[3] if x[:3] == ("com", "ID3D11Device", 23 * 8)]
    assert len(made) == 1, got[:1]
    desc = next(a for a in made[0][4:] if isinstance(a, (bytes, tuple)) and len(a) >= 1)
    raw = desc if isinstance(desc, bytes) else next(b for b in desc if isinstance(b, bytes))
    return raw


def filter_of(ctx, fn, quality, state):
    return struct.unpack("<I", desc_of(ctx, fn, quality, state)[:4])[0]


def check_inside_the_table(ctx):
    n = 0
    for quality in (0, 1, 2):
        for state in range(256):
            row = 2 if quality else 0
            index = row * 12 + (state & 7) * 2 + (state >> 4 & 1)
            got = filter_of(ctx, ctx.enhanced(NAME), quality, state)
            if index < 36:
                assert got == filter_of(ctx, ctx.original(NAME), row, state), (quality, state)
                n += 1
            else:
                assert got == LAST, (quality, state, got)
    assert n == 3 * 256 - 128


def check_quality_past_the_table(ctx):
    for quality in (3, 40, -1):
        assert filter_of(ctx, ctx.enhanced(NAME), quality, 0x72) == filter_of(ctx, ctx.enhanced(NAME), 2, 0x72)


def check_anisotropy(ctx):
    for quality, samples in enumerate((1, 16, 16)):
        for state in (0x13, 0x14, 0x02):
            got = desc_of(ctx, ctx.enhanced(NAME), quality, state)
            want = desc_of(ctx, ctx.original(NAME), 2 if quality else 0, state)
            assert struct.unpack_from("<I", got, 20)[0] == samples, (quality, state)
            assert got[:20] == want[:20] and got[24:] == want[24:], (quality, state)


CHECKS = [check_inside_the_table, check_anisotropy, check_quality_past_the_table]
