"""cgame_mp/cg_snapshot_mp.cpp: CG_ProcessSnapshots, and xanim/xanim.cpp's DObjUpdateClientInfo (Store builds).

CG_ProcessSnapshots runs with a queue of snapshots to read; what it calls is faked as far as it moves on: SetInitial and
Transition set snap, SetNext sets nextSnap, and every call is observed with its arguments. The inputs cover the first
snapshot (none, one that isn't active yet, several), a frame between two, past the next, more than a second behind and
before the first, a map restart, times and numbers that run backwards, a cubemap shot, the theater and its jumps, and an
item list of another client.
"""
import random
import struct

import store_globals
import symbols
from harness import OBJECTS

CG, CL, SNAPS = OBJECTS, OBJECTS + 0x100000, OBJECTS + 0x110000   # cg_t, clientActive_t, snapshot_s heads 0x40 apart
PLAYBACK, TREE, DOBJ = OBJECTS + 0x118000, OBJECTS + 0x119000, OBJECTS + 0x119100
MP = dict(latest=0x1C, snap=0x28, next=0x30, lerp=0x48084, time=0x4808C, damage=0x6B67C, bgs=0x6B8D8, clTime=0x70, clNum=0x78)
SP = dict(latest=0x24, snap=0x30, next=0x38, lerp=0x9C260, time=0x9C268, damage=None, bgs=0xD0A20, clTime=0xA0, clNum=0xA8)
STATE = {}


def layout(build):
    return SP if build == "t6sp_msstore" else MP


def i32(*x):
    return struct.pack(f"<{len(x)}i", *x)


def rd(mu, a, fmt="<Q"):
    return struct.unpack(fmt, bytes(mu.mem_read(a, struct.calcsize(fmt))))[0]


def snapshot(i):
    return SNAPS + 0x40 * i


def read_next(mu):
    s = STATE
    s["m"].observed.append(("read",))
    if not s["queue"]:
        return 0
    return snapshot(s["queue"].pop(0))


def moves(name, to, source=None):
    def fn(mu):
        m, l = STATE["m"], STATE["l"]
        given = m._arg(mu, 1, "q") if source is None else rd(mu, CG + l[source])
        m.observed.append((name, m._arg(mu, 0, "i"), given))
        m.program_write(CG + l[to], struct.pack("<Q", given))
        return 0
    return fn


def seen(name, n):
    def fn(mu):
        m = STATE["m"]
        m.observed.append((name, *[m._arg(mu, i, "q" if i else "i") for i in range(n)]))
        return 0
    return fn


def number(name):
    def fn(mu):
        m = STATE["m"]
        m.observed.append((name, m._arg(mu, 0, "i"), m._arg(mu, 1, "i")))
        return 0
    return fn


FAKES = {"CG_ReadNextSnapshot": read_next, "CG_SetInitialSnapshot": moves("initial", "snap"), "CG_SetNextSnap": moves("next", "next"),
         "CG_TransitionSnapshot": moves("transition", "snap", "next"), "AimAssist_Setup": seen("aim", 2),
         "CG_BuildItemList": seen("items", 2), "Com_Error": lambda mu: STATE["m"].observed.append(("error", STATE["m"]._arg(mu, 0, "i"))) or 0}
STORE = {"CG_MapReset": lambda mu: STATE["m"].observed.append(("reset",)) or 0, "CG_UpdateViewWeaponAnim": number("weapon")}
RESTART = {"Dvar_SetIntFromSource": number("dvar")}


def fakes(build):
    return dict(FAKES, **(STORE if build != "t6sp_msstore" else {}), **(RESTART if build != "t6mp_msstore" else {}))


def va(build, name):
    return symbols.resolve(build, name)[0]


def setup(build, p):
    l = layout(build)

    def run(w):
        STATE.update(m=w.m, l=l, queue=list(p["queue"]))
        w.u64(va(build, "?cgArray@@3PAUcg_t@@A"), CG)
        w.u64(va(build, "clients"), CL)
        w.write(va(build, "cl_maxLocalClients"), i32(1))
        w.write(CL + l["clTime"], i32(p["newestTime"]))
        w.write(CL + l["clNum"], i32(p["newest"]))
        w.write(CG + 0xC, i32(p["cubemap"]))
        w.write(CG + l["latest"], i32(p["latest"], 7))
        w.u64(CG + l["snap"], snapshot(p["snap"]) if p["snap"] is not None else 0)
        w.u64(CG + l["next"], snapshot(p["next"]) if p["next"] is not None else 0)
        w.write(CG + l["lerp"], struct.pack("<f", 0.25))
        w.write(CG + l["time"], i32(p["time"], p["time"] - 4, 5))
        if l["damage"]:
            w.write(CG + l["damage"], i32(p["damage"]))
        for i, (flags, time) in enumerate(p["snapshots"]):
            w.write(snapshot(i), i32(flags, 30, time, time + 1000))
        w.write(va(build, "cg_itemLocalClientNum"), i32(p["items"]))
        w.write(va(build, "?g_processEvents@@3HA"), i32(9))
        if build != "t6sp_msstore":
            demo = va(build, "?demo@@3UdemoMain@@A")
            w.write(demo + 0x88, i32(2 if p["demo"] else 0))
            w.write(demo + 0xB0688, bytes([p["inited"]]))
            w.u64(demo + 0xB0680, PLAYBACK)
            w.write(PLAYBACK + 0x10, bytes([p["jump"]]))
    return run


BASE = dict(newestTime=5000, newest=12, latest=11, cubemap=0, snap=0, next=1, time=5020, damage=0, queue=[2, 3],
            snapshots=[(0, 5000), (0, 5050), (0, 5100), (0, 5150), (0, 5200)], items=0, demo=0, inited=0, jump=0)


def params():
    out = [dict(BASE, **x) for x in (
        {}, dict(time=5050), dict(time=5075), dict(time=5099, damage=3), dict(time=5400), dict(time=4990), dict(time=6500),
        dict(next=0), dict(next=0, queue=[]), dict(next=0, queue=[], damage=5), dict(next=0, damage=5), dict(next=0, time=4000, queue=[]),
        dict(snap=None, next=None), dict(snap=None, next=None, queue=[]), dict(snap=None, next=None, damage=1, time=0),
        dict(snap=None, next=None, snapshots=[(0, 1), (0, 2), (2, 4950), (0, 5000), (0, 5050)], queue=[2, 3, 4]),
        dict(next=0, snapshots=[(0, 5000), (0, 5050), (4, 5100), (4, 5150), (4, 5200)], queue=[2, 3]),
        dict(next=0, snapshots=[(0, 5000), (0, 5050), (0, 4900), (0, 5150), (0, 5200)], queue=[2, 3]),
        dict(newest=5), dict(newest=11), dict(cubemap=1), dict(cubemap=1, queue=[]), dict(items=1), dict(items=-1),
        dict(demo=1, newest=5), dict(demo=1, inited=1), dict(demo=1, inited=1, jump=1), dict(demo=1, inited=1, jump=1, queue=[]),
        dict(demo=1, next=0, snapshots=[(0, 5000), (0, 5050), (4, 4900), (4, 5150), (4, 5200)]))]
    rnd = random.Random(0x14015DD00)
    for _ in range(150):
        times = [rnd.choice([5000, 5033])]
        for _ in range(4):
            times.append(times[-1] + rnd.choice([0, 17, 50, 50, 50, 1100, -20]))
        first = rnd.random() < 0.2
        out.append(dict(BASE, snapshots=[(rnd.choice([0, 0, 0, 0, 1, 2, 4]), t) for t in times], time=rnd.randrange(4950, 5300),
                        snap=None if first else 0, next=None if first else rnd.choice([0, 1]), queue=[2, 3, 4][:rnd.randrange(0, 4)],
                        damage=rnd.choice([0, 0, 40]), newest=rnd.randrange(9, 14), items=rnd.choice([0, 0, 1]),
                        demo=rnd.random() < 0.2, inited=rnd.randrange(2), jump=rnd.random() < 0.3))
    return out


def anim_setup(p):
    def run(w):
        STATE.update(m=w.m)
        w.u64(DOBJ, TREE if p["tree"] else 0)
        w.write(DOBJ + 0x14, i32(0))
        w.write(TREE + 8, struct.pack("<H", p["children"]))
    return run


def old_time(mu):
    m = STATE["m"]
    from unicorn.x86_const import UC_X86_REG_XMM3
    sync = m._arg(mu, 2, "q")
    m.observed.append(("old", m._arg(mu, 1, "i"), mu.reg_read(UC_X86_REG_XMM3) & 0xFFFFFFFF, m._arg(mu, 4, "i") & 0xFF,
                       rd(mu, sync, "<I"), rd(mu, sync + 8, "<H"), rd(mu, DOBJ + 0x14, "<i")))
    if STATE.get("drop"):
        m.program_write(TREE + 8, b"\0\0")
    return 0


def notes(mu):
    m = STATE["m"]
    from unicorn.x86_const import UC_X86_REG_XMM2
    m.observed.append(("notes", m._arg(mu, 1, "i"), mu.reg_read(UC_X86_REG_XMM2) & 0xFFFFFFFF, m._arg(mu, 3, "i"), rd(mu, DOBJ + 0x14, "<i")))
    return 0


ANIM_FAKES = {"XAnimUpdateOldTime": old_time, "XAnimUpdateTimeAndNotetrack": notes}
ANIMS = [{"args": [DOBJ, ("f", dt), flags], "setup": anim_setup(dict(tree=tree, children=children))}
         for dt in (0.0, 0.004, 0.05) for flags in (0, 2, 3) for tree, children in ((0, 0), (1, 0), (1, 77))]

BUILD = store_globals.store_build()
CASES = [{"name": "CG_ProcessSnapshots", "ret": "void", "builds": ["t6mp_msstore", "t6zm_msstore"], "fakes": fakes(BUILD),
          "inputs": [{"args": [0], "setup": setup(BUILD, p)} for p in params()]},
         {"name": "DObjUpdateClientInfo", "ret": "void", "builds": ["t6mp_msstore", "t6zm_msstore", "t6sp_msstore"],
          "fakes": ANIM_FAKES, "inputs": ANIMS}]
