"""P0237 (B1362): motion is drawn at the frame's exact time, not at a whole millisecond (Store MP, ZM).

Stretches of play at 144, 240 and 700 frames a second, with the performance counter telling the frames' real starts and
the game's clock what the exe makes of them (whole milliseconds, averaged over three frames):
- one's own player, running steadily, moves the same distance every frame, where whole milliseconds are a quarter off;
- what is between two snapshots does too (frameInterpolation), and never leaves them;
- a paused clock draws a standing picture, and a jump of the clock starts again from the game's own time;
- something on a known path is at its exact place while a frame is drawn, and bit for bit where the original puts it
  at any other time: every kind of path, on the server and once the drawing is over.
"""
import random
import struct

from unicorn import x86_const as x86

import test_cg_predict_mp as P
import test_cg_snapshot_mp as N
import test_fixed_movement as F
from test_bg_weapons_view_parts import sinf
from test_framepace import _map

BUILDS = ["t6mp_msstore", "t6zm_msstore", "t6sp_msstore"]
PATCH = "P0237"
FREQUENCY = 10_000_000
BETWEEN, PATH, OUT = 0x48084, P.OBJECTS + 0x13E000, P.OBJECTS + 0x13E100
i32, f32 = P.i32, P.f32


MAPS = {}


def exported(ctx, name):
    return MAPS.setdefault(ctx.build, MAPS.get(ctx.build) or _map(ctx))[f"?{name}@@3_JA"]


class Exact(F.Game):
    """F.Game with the performance counter, and two snapshots 50 ms apart around the frame."""
    begin, stopped = 0, False

    def setup(self, now):
        base = super().setup(now)

        def run(w):
            base(w)
            w.u64(exported(self.ctx, "com_frameStart"), self.begin)
            w.u64(exported(self.ctx, "com_frameStartFrequency"), FREQUENCY)
            first = self.start + (now - self.start) // 50 * 50
            w.write(P.SNAP + 8, i32(first))
            w.write(P.NEXT + 8, i32(first + 50))
            w.write(F.CG + 0x48088, i32(now - self.last))
            w.write(F.CL + 0x70, i32(now) + i32(0) + i32(0))
            w.write(self.va("cg_itemLocalClientNum"), i32(0))
            w.write(PATH, bytes(0x90))
            w.u64(PATH, PATH + 0x80)
            w.write(PATH + 0x88, b"\1\0")
            self.first = first
        return run

    def fakes(self):
        return dict(super().fakes(), Sys_IsMainThread=lambda mu: 1, CG_ReadNextSnapshot=lambda mu: 0, CG_BuildItemList=lambda mu: 0,
                    XAnimUpdateOldTime=self.animate, XAnimUpdateTimeAndNotetrack=lambda mu: 0)

    def animate(self, mu):
        self.passed = struct.unpack("<f", struct.pack("<I", mu.reg_read(x86.UC_X86_REG_XMM3) & 0xFFFFFFFF))[0]
        return 0

    def pmove(self, mu):
        """The movement made past the frame's millisecond is no step of the player's."""
        ran = self.ran
        if P.rd(mu, self.m._arg(mu, 0, "q"), "<Q") != F.PS:
            self.ran = []
        super().pmove(mu)
        self.ran = ran
        return 0

    def frame(self, now):
        self.call("CG_ProcessSnapshots", now)
        super().frame(now)

    def call_with(self, name, now, args):
        fakes = self.ctx.hooks({k: (lambda f: lambda mu: f(mu))(f) for k, f in self.fakes().items()})
        got = self.m.call(self.fn(name), args, "void", self.setup(now), fakes, {})
        for a, data in self.restore:
            self.m.mu.mem_write(a, data)
        assert not (isinstance(got[0], str) and got[0]), (name, got[0])
        self.kept.update(got[2])

    def run_at(self, fps, length, clock=None):
        """[(the frame's exact ms, the game's, where the player is, the time between the snapshots)]"""
        out, recent, now, before = [], [int(1000 / fps)] * 3, self.start, 0
        for n in range(1, int(length * fps / 1000)):
            exact = n * 1000 / fps
            self.begin = 7_000_000 + round(exact * FREQUENCY / 1000)
            recent = recent[1:] + [int(exact) - before]
            before = int(exact)
            # the average carries its remainder, as Com_FrameAfterWait's index does
            now += (sum(recent) + n % 3) // 3 if clock is None else clock(n)
            whole = f32((now - self.start) % 50 / 50)  # what CG_ProcessSnapshots leaves
            self.kept.update({F.CG + BETWEEN + i: whole[i:i + 1] for i in range(4)})
            self.frame(int(now))
            between, = self.value(F.CG + BETWEEN, "<f")
            out.append((exact, now, self.shown[-1]["pos"], self.first + between * 50))
        return out


def spread(values):
    steps = [b - a for a, b in zip(values, values[1:])]
    mean = sum(steps) / len(steps)
    return max(abs(s - mean) for s in steps) / mean


def runner(ctx):
    """On the ground at the speed the keys hold it at"""
    g = Exact(ctx, F.Script())
    g.snap = (g.start, (0.0, 0.0, 0.0), (1400 / 5.5, 0.0, 0.0), 0x3FD, 0)
    return g


def check_motion_is_even(ctx):
    if ctx.build == "t6sp_msstore":
        return  # the campaign's client is laid out otherwise: check_off_is_the_original has it
    for fps in (144, 240, 700):
        frames = runner(ctx).run_at(fps, 450)[-int(fps * 0.3):]
        clock = spread([f[1] for f in frames])
        player = spread([f[2][0] for f in frames])
        others = spread([f[3] for f in frames])
        assert clock > 0.1, (fps, clock)  # what there is to repair
        assert player < clock * 0.25 and others < clock * 0.25, (fps, clock, player, others)


def check_pause_and_jumps(ctx):
    if ctx.build == "t6sp_msstore":
        return  # the campaign's client is laid out otherwise: check_off_is_the_original has it
    # paused: after a frame or two nothing moves any more
    g = runner(ctx)
    frames = g.run_at(240, 160, clock=lambda n: 4 if n < 20 else 0)
    assert len({f[2] for f in frames[22:]}) == 1 and len({f[3] for f in frames[22:]}) == 1, frames[20:26]
    # a jump of the clock: that frame is drawn at the game's own time
    g = runner(ctx)
    frames = g.run_at(240, 160, clock=lambda n: 40 if n == 20 else 4)
    assert abs(frames[19][3] - frames[19][1]) < 0.01, frames[19]


def path(rnd, kind):
    return struct.pack("<iii6f", kind, rnd.randrange(99000, 101000), rnd.choice([0, 1, 300, 1500, 4000]),
                       *[rnd.uniform(-900, 900) for _ in range(6)])


SINE = {"api-ms-win-crt-math-l1-1-0.dll!sinf": (sinf, 0)}


def place(ctx, fn, tr, at, g=None, now=0):
    gravity = P.OBJECTS + 0x13D000

    def setup(w):
        if g:
            g.setup(now)(w)
        w.write(PATH, tr)
        for i, name in enumerate(("bg_gravity", "bg_lowGravity", "bg_moonGravity")):
            w.u64(P.va(ctx.build, name), gravity + 0x100 * i)
            w.write(gravity + 0x100 * i + 0x18, i32(2))
            w.write(gravity + 0x100 * i + 0x20, f32((800.0, 350.0, 136.0)[i]))
    hooks = ctx.hooks({"Sys_IsMainThread": lambda mu: 1, "Com_Error": lambda mu: 0})
    ctx.imports(SINE)
    got = ctx.m.call(fn("BG_EvaluateTrajectory"), [PATH, at, OUT], "void", setup, hooks, {})
    if g:
        for a, data in g.restore:
            g.m.mu.mem_write(a, data)
    assert not (isinstance(got[0], str) and got[0]), got[0]
    return b"".join(got[2].get(OUT + i, b"\0") for i in range(12))


KINDS = (3, 4, 5, 6, 7, 8, 9, 11, 12, 13, 15)


def check_paths(ctx):
    if ctx.build == "t6sp_msstore":
        return  # the campaign's client is laid out otherwise: check_off_is_the_original has it
    rnd = random.Random(1362)
    for kind in KINDS:
        for _ in range(12):
            tr, at = path(rnd, kind), rnd.randrange(98500, 105000)
            assert place(ctx, ctx.enhanced, tr, at) == place(ctx, ctx.original, tr, at), (kind, at)
    g = Exact(ctx, F.Script())
    exact, now, _, between = g.run_at(240, 130)[-1]
    offset = between - now
    assert 0.05 < abs(offset) < 1.5, offset
    straight = struct.pack("<iii6f", 3, now - 100, 0, 0, 0, 0, 1000.0, 0, 0)
    x = lambda raw: struct.unpack("<3f", raw)[0]
    assert abs(x(place(ctx, ctx.enhanced, straight, now, g, now)) - (100 + offset)) < 0.01
    # any other time is someone else's question
    assert x(place(ctx, ctx.enhanced, straight, now + 50, g, now)) == 150.0
    # one that stops, stops
    for left, want in ((100, 100.0), (99, 99.0)):
        tr = struct.pack("<iii6f", 4, now - 100, left, 0, 0, 0, 1000.0, 0, 0)
        assert x(place(ctx, ctx.enhanced, tr, now, g, now)) <= want + 0.001
    g.call("CG_DrawnOffsetDone", now)
    assert x(place(ctx, ctx.enhanced, straight, now, g, now)) == 100.0


def check_animations(ctx):
    """A client model's animations get the frames' real time: 1/240 of a second each, and in the end the game's."""
    if ctx.build == "t6sp_msstore":
        return
    g = runner(ctx)
    passed, whole = [], 0
    base = g.frame

    def frame(now):
        nonlocal whole
        g.call("CG_ProcessSnapshots", now)
        whole = now - g.last
        g.passed = None
        g.call_with("DObjUpdateClientInfo", now, [PATH, ("f", whole * struct.unpack("<f", f32(0.001))[0]), 2])
        passed.append((whole, g.passed * 1000))
        base(now)
    g.frame = frame
    g.run_at(240, 450)
    late = passed[40:]
    assert max(abs(w - 1000 / 240) for w, _ in late) > 0.8 and max(abs(p - 1000 / 240) for _, p in late) < 0.25, late[:9]
    assert abs(sum(w for w, _ in passed) - sum(p for _, p in passed)) < 1.6
    # another time than the frame's is the caller's own
    g.call("CG_ProcessSnapshots", g.last)
    g.call_with("DObjUpdateClientInfo", g.last, [PATH, ("f", 0.05), 0])
    assert abs(g.passed - 0.05) < 1e-9


def check_off_is_the_original(ctx):
    """cg_exactTime 0: every way through CG_ProcessSnapshots is the original's, in the campaign too."""
    for p in N.params():
        got = []
        for fn in (ctx.original, ctx.enhanced):
            hooks = ctx.hooks(dict(N.fakes(ctx.build), _Dvar_RegisterBool=lambda mu: F.DVAR))
            base = N.setup(ctx.build, p)

            def setup(w):
                base(w)
                w.write(F.DVAR + 0x18, i32(1))
                w.write(F.DVAR + 0x20, b"\0")
            r = ctx.m.call(fn("CG_ProcessSnapshots"), [0], "void", setup, hooks, {})
            assert not (isinstance(r[0], str) and r[0]), (p, r[0])
            game = {a: v for a, v in ctx.canon.writes(r[2]).items() if N.OBJECTS <= a < N.OBJECTS + 0x200000}
            got.append((game, [x for x in r[3]]))
        assert got[0] == got[1], (p, got)


CHECKS = [check_motion_is_even, check_pause_and_jumps, check_paths, check_animations, check_off_is_the_original]
