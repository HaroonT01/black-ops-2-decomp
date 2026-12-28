"""P0221: the game's sound mixer, rewritten to mix 64 frames at a time (enhanced/sound/sound_mixer.cpp, sd_mix_thread.cpp).

check_against_the_original builds sound_mixer_host.cpp, which maps the pinned exe and runs its mixing natively beside the
rewritten one: with the original's block and its faults the two agree to rounding, for voices, reverb, ducking, limiters,
equalizer and radio effect; shorter blocks sound the same; and pitched sounds are cleaner. check_thread runs the thread
in the emulator with what feeds it stood in for: what it calls and how often, and that it stops when told to.
"""
import os
import platform
import struct
import subprocess
import tempfile
from pathlib import Path

import unicorn.x86_const as X

import symbols

BUILDS = ["t6mp_msstore", "t6zm_msstore", "t6sp_msstore"]
PATCH = "P0221"


def check_against_the_original(ctx):
    if platform.system() != "Linux" or platform.machine() != "x86_64":
        return
    root = Path(__file__).resolve().parents[2]
    with tempfile.TemporaryDirectory() as tmp:
        exe, image = Path(tmp) / "mixer", Path(tmp) / "image"
        image.write_bytes(symbols_image(ctx))
        subprocess.run([os.environ.get("CXX", "clang++"), "-std=c++17", "-O2", "-no-pie", "-DT6_STORE", "-ffp-contract=off",
                        "-fno-strict-aliasing", "-I", root, "-I", root / "enhanced/include",
                        root / "tests/enhanced/sound_mixer_host.cpp", root / "enhanced/sound/sound_mixer.cpp", "-o", exe], check=True)
        result = subprocess.run([exe, image, ctx.build], capture_output=True, text=True)
        assert result.returncode == 0, f"{result.returncode}\n{result.stdout[-3000:]}"


def symbols_image(ctx):
    from harness import Image, original_exe
    return bytes(Image(original_exe(ctx.build)).data)[:0x5000000]


def check_thread(ctx):
    mu = ctx.m.mu
    va = lambda name: symbols.resolve(ctx.build, name)[0]
    run, exit_, flying, submitted, new, now, used, aux, vcs = (va(n) for n in (
        "?g_sd_threadRun@@3HC", "?g_sd_threadExit@@3HC", "?g_sd_buffersFlying@@3JC", "?g_sd_buffersSubmitted@@3IC",
        "?g_sd_mixNewParam@@3REAUSoundMixSnapshot@@EA", "?g_sd_mixParam@@3PEAUSoundMixSnapshot@@EA", "?g_sd_mixParamsUsed@@3JC",
        "?g_sd_auxCallback@@3P6A_NPEAMII@ZEA", "?g_sd_vcsCallback@@3P6A_NPEAMIIPEA_N@ZEA"))
    mutex, stop, voices = (va(n) for n in ("?g_sd_bufferSubmitMutex@@3USoundSubmitMutex@@A", "?g_sd_voiceStop@@3RCHC",
                                           "?g_sd_voices@@3PAUSoundMixVoice@@A"))
    reg, r32 = mu.reg_read, lambda at: struct.unpack("<i", mu.mem_read(at, 4))[0]
    calls, waits = [], []

    def log(name):
        def fn(mu):
            calls.append((name, reg(X.UC_X86_REG_RCX), reg(X.UC_X86_REG_RDX) & 0xFFFFFFFF, reg(X.UC_X86_REG_R8) & 0xFFFFFFFF))
            return 0
        return fn

    def finish(mu):  # as the exe's: the voice is free again
        log("finish")(mu)
        ctx.m.program_write(reg(X.UC_X86_REG_RCX), struct.pack("<i", 0))
        ctx.m.program_write(stop, bytes(400))
        return 0

    def wait(mu):  # full: play four, and stop after a while
        waits.append(r32(flying))
        ctx.m.program_write(flying, struct.pack("<i", r32(flying) - 4))
        if len(waits) == 5:
            ctx.m.program_write(run, struct.pack("<i", 0))
        mu.reg_write(X.UC_X86_REG_RAX, 0)
    ctx.m.on_import("kernel32.dll!WaitForSingleObject", wait)
    ctx.m.on_import("kernel32.dll!SetEvent", lambda mu: mu.reg_write(X.UC_X86_REG_RAX, 1))
    ctx.m.on_import("kernel32.dll!GetCurrentThreadId", lambda mu: mu.reg_write(X.UC_X86_REG_RAX, 77))
    import math
    from test_sound_output import real
    for name in ("sin", "cos", "log10"):
        ctx.imports({f"api-ms-win-crt-math-l1-1-0.dll!{name}": (real(getattr(math, name)), 1)})

    def single(function):
        def fn(m, mu):
            v, = struct.unpack("<f", struct.pack("<I", mu.reg_read(X.UC_X86_REG_XMM0) & 0xFFFFFFFF))
            w, = struct.unpack("<f", struct.pack("<I", mu.reg_read(X.UC_X86_REG_XMM1) & 0xFFFFFFFF))
            mu.reg_write(X.UC_X86_REG_XMM0, struct.unpack("<I", struct.pack("<f", function(v, w)))[0])
        return fn

    def power(m, mu):
        a, b = (struct.unpack("<d", struct.pack("<Q", mu.reg_read(r) & (1 << 64) - 1))[0] for r in (X.UC_X86_REG_XMM0, X.UC_X86_REG_XMM1))
        mu.reg_write(X.UC_X86_REG_XMM0, struct.unpack("<Q", struct.pack("<d", a ** b))[0])
    ctx.imports({"api-ms-win-crt-math-l1-1-0.dll!pow": (power, 2), **{
        f"api-ms-win-crt-math-l1-1-0.dll!{n}f": (single(f), 2) for n, f in (
            ("pow", lambda a, b: a ** b), ("sin", lambda a, b: math.sin(a)), ("cos", lambda a, b: math.cos(a)),
            ("log10", lambda a, b: math.log10(a)))}})
    named = {"SD_DecodersUpdate": log("decoders"), "SD_VoicesUpdate": log("voices"), "SD_VoiceFinish": finish,
             "SD_RecordMix": log("record"), "SND_PossiblyUpdate": log("update"), "VCS_AudioCallback": log("chat")}
    fakes = ctx.hooks({n: f for n, f in named.items() if symbols.resolve(ctx.build, n)})

    def setup(w):
        params = [w.alloc(struct.pack("<2f", 48000, 1).ljust(0x200, b"\0")) for _ in range(2)]
        w.write(run, struct.pack("<iiI", 1, 0, 0))
        w.write(flying, struct.pack("<i", 0))
        w.write(mutex, struct.pack("<QiiQ", 0, 0, 0, mutex))
        w.write(new, struct.pack("<QQ", params[1], params[0]))
        w.write(params[0] + 0x70, struct.pack("<i", 1))
        w.write(used, struct.pack("<i", 2))
        w.write(aux, bytes(8))
        w.write(vcs, struct.pack("<Q", va("VCS_AudioCallback") if symbols.resolve(ctx.build, "VCS_AudioCallback") else 0))
        w.write(voices, bytes(0x1A8 * 100))
        w.write(stop, bytes(12) + struct.pack("<i", 1) + bytes(384))
        return []
    got = ctx.m.call(ctx.enhanced("SD_MixThread"), [], "void", setup, fakes, limit=0)
    assert not isinstance(got[0], str), got[0]
    count = lambda name: sum(c[0] == name for c in calls)
    blocks = 24 + 4 * 4
    word = lambda at: struct.unpack("<i", b"".join(got[2].get(at + i, b"\0") for i in range(4)))[0]
    assert waits == [24] * 5, waits
    assert (count("decoders"), count("voices"), word(submitted)) == (blocks, blocks, blocks), calls[:8]
    assert count("record") == (0 if ctx.build == "t6sp_msstore" else blocks // 4) and count("update") == blocks // 16 and count("finish") == 1, calls
    assert [c[1] for c in calls if c[0] == "finish"] == [voices + 3 * 0x1A8]
    assert all(c[2:] == (256, 2) for c in calls if c[0] == "chat"), calls
    assert word(exit_) == 1 and word(used) == 1, (word(exit_), word(used))


CHECKS = [check_against_the_original, check_thread]
