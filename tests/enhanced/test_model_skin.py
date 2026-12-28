"""P0223: animated models bent by the graphics card (enhanced/gfx_vk/r_model_skin.cpp).

- The engine's own R_SkinXModelCmd, over models of rigid and weighted surfaces with random bones, gives what
  tests/vulkan/skin_reference.h computes, bit for bit: the reference tests/vulkan/test_device.py and
  tests/d3d12/model_skin.cpp hold the shaders to. The vertices the reference takes are packed here as WriteSkinVertices
  packs them.
- In the Vulkan build (run.py --vulkan) the replaced R_SkinXModelCmd, without a renderer and so on the CPU, leaves the same
  bytes as the original: the bones, the order of the surfaces, the skipped and the uncached ones.
"""
import ctypes
import os
import random
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

import symbols

BUILDS = ["t6mp_msstore", "t6zm_msstore", "t6sp_msstore"]
PATCH = "P0223"
ROOT = Path(__file__).resolve().parents[2]
WEIGHTED = 0x80


def reference(tmp):
    source, lib = Path(tmp) / "reference.cpp", Path(tmp) / "reference.so"
    source.write_text('#include "tests/vulkan/skin_reference.h"\nextern "C" void Skin(const SkinInput *in, const float *bones, SkinOutput *out, int count)\n'
                      "{ for (int i = 0; i < count; ++i) SkinVertex(in[i], bones, &out[i]); }\n")
    subprocess.run([os.environ.get("CXX", "clang++"), "-std=c++17", "-O2", "-ffp-contract=off", "-fPIC", "-shared", "-I", ROOT, source, "-o", lib], check=True)
    return ctypes.CDLL(str(lib))


class Blob:
    """What the command points at, in one buffer whose address is known beforehand."""

    def __init__(self, base):
        self.base, self.data = base, bytearray(0x40)

    def add(self, data, align=16):
        while len(self.data) % align:
            self.data.append(0)
        self.data += data
        return self.base + len(self.data) - len(data)


def pose(rng):
    return struct.pack("<8f", *[rng.uniform(-1, 1) for _ in range(4)], *[rng.uniform(-300, 300) for _ in range(3)], rng.uniform(0.5, 2))


def make(rng, base):
    """A command of three models' surfaces; (blob, the cache's offset and
    size, [(offset, packed vertices, vertex count, (first bone, bones, where their base pose is))])"""
    blob = Blob(base)
    models = [(0, 12), (12, 30), (42, 5)]
    bone_count = 47
    mats = blob.add(b"".join(pose(rng) for _ in range(bone_count)))
    surfaces, expected, cache_at = [], [], 0
    for first, count in models:
        base_mat = blob.add(b"".join(pose(rng) for _ in range(count)))
        for kind in ("rigid", "weighted", "skipped", "pieces", "rigid", "weighted"):
            if kind == "skipped":
                surfaces.append(struct.pack("<i", -2))
                continue
            if kind == "pieces":  # drawn by their placement: a surface and two pieces after it, passed over
                surfaces.append(struct.pack("<iIQQBBHHBB", -18, 0, 0, base_mat, first, count, 0, 0, 0, 0) + bytes(8) + bytes(0x50))
                continue
            groups = [rng.randrange(0, 9) for _ in range(4)] if kind == "weighted" else [rng.randrange(1, 9) for _ in range(3)]
            if not any(groups):
                groups[0] = 1
            total = sum(groups)
            verts = b"".join(struct.pack("<4f4I", *[rng.uniform(-80, 80) for _ in range(3)], rng.choice((1.0, -1.0)), *[rng.getrandbits(32) for _ in range(4)])
                             for _ in range(total))
            packed, blend, lists, at = bytearray(), b"", b"", 0
            for g, n in enumerate(groups):
                bone = rng.randrange(count)
                if kind == "rigid":
                    lists += struct.pack("<HH", bone * 64, n) + bytes(12)
                for _ in range(n):
                    bones, weights = [bone, 0, 0, 0], [0, 0, 0]
                    if kind == "weighted":
                        bones[0] = rng.randrange(count)
                        blend += struct.pack("<H", bones[0] * 64)
                        for i in range(g):
                            bones[i + 1], weights[i] = rng.randrange(count), rng.randrange(1, 21845)
                            blend += struct.pack("<HH", bones[i + 1] * 64, weights[i])
                    packed += verts[at * 32:at * 32 + 32] + bytes(bones) + struct.pack("<HHI", *weights)
                    at += 1
            vert_at, blend_at, list_at = blob.add(verts), blob.add(blend or bytes(2)), blob.add(lists or bytes(16))
            weighted = kind == "weighted"
            xsurf = blob.add(struct.pack("<BBHHHHxxxxxxQ4hQQQQQQ", 0, 0 if weighted else len(groups), WEIGHTED if weighted else 0, total, 0, 0, 0,
                                         *(groups if weighted else (0, 0, 0, 0)), blend_at if weighted else 0, 0, vert_at, 0, list_at, 0) + bytes(0x20))
            uncached = rng.random() < 0.25
            surfaces.append([xsurf, base_mat, first, count, cache_at, uncached])
            expected.append((cache_at, bytes(packed), total, (first, count, base_mat - base)))
            cache_at += total * 32
    out = blob.add(bytes(cache_at), 32)
    data = b"".join(s if isinstance(s, bytes) else
                    struct.pack("<iIQQBBHHBBQ", -1 if s[5] else s[4], 0, s[0], s[1], s[2], s[3], 0, 0, 0, 0, out + s[4] if s[5] else 0) for s in surfaces)
    parts = [0, 0, 0, 0, 0]
    for bone in range(bone_count):
        if rng.random() < 0.95:
            parts[bone >> 5] |= 0x80000000 >> (bone & 31)
    blob.data[0:0x32] = struct.pack("<QQ5I3fH", blob.add(data), mats, *parts, *[rng.uniform(-500, 500) for _ in range(3)], len(surfaces))
    return blob, out - base, cache_at, expected


def matrices(m, functions, blob, first, count, base_at):
    """The bones as the engine composes them: from its own functions, as 12 floats each."""
    compose, forward, inverse = functions
    mats = struct.unpack_from("<Q", blob.data, 8)[0] - blob.base
    parts, view = struct.unpack_from("<5I", blob.data, 0x10), struct.unpack_from("<3f", blob.data, 0x24)
    result = b""
    f32 = lambda x: struct.unpack("<f", struct.pack("<f", x))[0]
    for bone in range(count):
        at = first + bone
        if not parts[at >> 5] & 0x80000000 >> (at & 31):
            result += bytes(48)
            continue
        inv = m.call(inverse, [bytes(blob.data[base_at + bone * 32:base_at + bone * 32 + 32]), bytes(64)], "void")[1][1]
        fwd = bytearray(m.call(forward, [bytes(blob.data[mats + at * 32:mats + at * 32 + 32]), bytes(64)], "void")[1][1])
        place = struct.unpack_from("<3f", fwd, 48)
        struct.pack_into("<3f", fwd, 48, *[f32(place[i] - view[i]) for i in range(3)])
        got = m.call(compose, [inv, bytes(fwd), bytes(64)], "void")[1][2]
        result += b"".join(got[16 * r:16 * r + 12] for r in range(4))
    return result


def check_commands(ctx):
    m, rng = ctx.m, random.Random(0x778FB0)
    original = ctx.original("R_SkinXModelCmd")
    functions = [ctx.original(n) for n in ("Store_ComposeSkinMatrix", "Store_QuatToSkinMatrix", "Store_QuatToInverseSkinMatrix")]
    cache = next(va for name, (va, kind) in symbols.table(ctx.build).items() if kind == "data" and "store_142C3E760" in name)
    # the original asks which thread it is, for its developers' dump of a surface (off)
    ctx.imports({"kernel32.dll!GetCurrentThreadId": (lambda m, mu: 77, 0)})
    replaced = None
    if "--vulkan" in sys.argv:
        replaced = ctx.enhanced("R_SkinXModelCmd")
    compared = 0
    with tempfile.TemporaryDirectory() as tmp:
        lib = reference(tmp)
        for case in range(6):
            blob, out, size, expected = make(rng, m.heap)

            def setup(w):
                w.ptr(cache, m.heap + out)

            want = m.call(original, [bytes(blob.data)], "void", setup)
            assert want[0] is None, want[0]
            skinned = want[1][0][out:out + size]
            for offset, packed, total, model in expected:
                bones = matrices(m, functions, blob, *model)
                got = ctypes.create_string_buffer(total * 32)
                lib.Skin(packed, bones, got, total)
                assert got.raw == skinned[offset:offset + total * 32], (case, offset, total)
                compared += total
            if replaced:
                got = m.call(replaced, [bytes(blob.data)], "void", setup)
                assert got[0] is None, got[0]
                assert got[1][0] == want[1][0], (case, "replaced")
    assert compared > 200, compared


CHECKS = [check_commands]
