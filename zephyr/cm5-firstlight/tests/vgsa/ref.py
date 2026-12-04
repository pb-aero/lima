#!/usr/bin/env python3
"""ref.py — the Python side of the VGSA parity test (tests/vgsa/run.sh).

  gen  <clips_dir|-> <vgsa_dir> <out.scn> <kind> <seed>   write a scenario (D lines from the deck's real WAVs)
  py   <vgsa_dir> <scn> <out_trace>                       run it through vgsa_callouts.py + stall_recovery.py

<vgsa_dir> holds vgsa_callouts.py and stall_recovery.py as `git show` took them from aeronode at the pinned commit;
nothing here edits them. The scenario drives them the way cue_player.py does (block(), dsma(), the cut), and the
trace prints every output and every piece of state with %.17g, so the C side (test_vgsa.c) must match bit for bit.

FakeLadder is NOT DELTA's CalloutLadder (aerosim is not readable here): it is a stand-in with the same call shape,
written identically in test_vgsa.c, so the trace checks the plumbing into and out of the ladder, not its rules.
"""
import os
import random
import sys

KEYS = ("roll_left", "roll_right", "pitch_up", "pitch_down",
        "dsma:caution_15", "dsma:caution_10", "dsma:caution_5", "dsma:stall")
WORDS = ("caution_15", "caution_10", "caution_5", "stall")


def load(vgsa_dir):
    sys.path.insert(0, vgsa_dir)
    import stall_recovery as SR      # noqa: E402
    import vgsa_callouts as VC       # noqa: E402
    return VC, SR


def g(x):
    return "None" if x is None else "%.17g" % x


# ── the stand-in ladder (identical in test_vgsa.c) ─────────────────────────────────────────────────────────────────
class FakeLadder:
    RUNGS = (15.0, 10.0, 5.0, 0.0)

    def __init__(self, emit):
        self.band = 0
        self.emit = emit

    def reset(self):
        self.band = 0

    def update(self, inp, t):
        v, mute, buf, quiet = inp["speed"]["v"], inp["mute"], inp["buffet"], inp["quiet_rungs"]
        self.emit("L t=%s v=%s mute=%d buffet=%d quiet=%s" % (g(t), g(v), mute, buf, ",".join(quiet) or "-"))
        if v is None:
            self.band = 0
            return []
        level = sum(1 for r in self.RUNGS if v < r)
        if mute or level <= self.band:
            self.band = level
            return []
        out = [WORDS[i] for i in range(self.band, level) if WORDS[i] not in quiet][-1:]
        self.band = level
        return out


# ── scenarios ──────────────────────────────────────────────────────────────────────────────────────────────────────
def gen(clips_dir, vgsa_dir, out, kind, seed):
    VC, _ = load(vgsa_dir)
    rnd = random.Random("%s/%d" % (kind, seed))
    if clips_dir != "-":
        dur = VC.clip_durations(clips_dir)
    else:
        dur = {k: rnd.uniform(0.4, 1.4) for k in KEYS}
    if kind == "edges" and seed % 2:
        dur.pop(rnd.choice(KEYS), None)             # a missing WAV silences that one phrase
    L = ["D %s %r" % (k, dur[k]) for k in KEYS if k in dur]
    # direct checks of the law, the repeat gap and the quaternion maths on the exact edges (W lines)
    edges = [(5.0, 0.0, 0.0), (-5.0, 0.0, 0.0), (4.999999999999999, 5.000000000000001, 0.0), (0.0, -5.0, 0.0),
             (0.0, 5.0, 0.0), (5.0, 5.0, 0.0), (-5.0, -5.0, 0.0), (0.0, 0.0, -0.0), (0.0, 0.0, 0.0), (-0.0, -0.0, -0.0),
             (0.0, 90.0, 0.0), (0.0, -90.0, 0.0), (180.0, 0.0, 0.0), (-180.0, 45.0, 90.0), (30.0, 89.9999999, 0.0),
             (90.0, 0.0, 0.0), (120.0, 60.0, -0.0), (1e-300, 0.0, 0.0), (-95.0, -95.0, 0.0), (400.0, -400.0, 720.0)]
    edges += [(rnd.uniform(-180, 180), rnd.uniform(-90, 90), rnd.uniform(-180, 180)) for _ in range(30)]
    L += ["W %r %r %r" % e for e in edges]
    now = 1000.0 + rnd.random() * 500
    roll = pitch = 0.0
    agl = 0.0
    vgsa = 1
    seq = rnd.randint(0, 50)
    tick = 0
    freeze_until = none_until = 0.0
    stall_at = None
    no_drop = 0
    margin = 40.0
    yaw = 0.0
    n = 3000 if kind == "flight" else 1500
    for i in range(n):
        step = 0.02
        r = rnd.random()
        if r < 0.004:
            step = rnd.choice([0.0, 0.6, 1.3, 3.0])  # same instant twice, a dt clamp, a long gap
        elif r < 0.05:
            step = rnd.uniform(0.001, 0.05)
        now += step
        # attitude
        phase = i % 600
        if kind == "edges" and 300 <= phase < 600:   # quiet 3 s, then roll AND pitch due at once: the round robin
            roll, pitch = (0.0, 0.0) if phase >= 450 else (30.0 + rnd.random(), 20.0)
        elif kind == "edges" and rnd.random() < 0.05:
            roll = rnd.choice([5.0, -5.0, 4.999999999999999, 180.0, -179.9, 0.0, -0.0, 90.0])
            pitch = rnd.choice([5.0, -5.0, 89.99999, 90.0, -90.0, 0.0, 5.000000000000001])
        elif stall_at is not None:
            age = now - stall_at
            if no_drop == 1:                         # a ground cue test / a mush: the nose never goes below -2
                pitch = 6.0 - 0.5 * age
            elif no_drop == 2:                       # the nose dips and wobbles about -2, never level for 2 s: the cap
                pitch = 8.0 - 4.0 * age if age < 3 else (-3.0 if int(age) % 2 else -1.0)
            else:
                pitch = 10.0 - 4.0 * age if age < 5 else min(2.0, -10.0 + 2.0 * (age - 5))
            roll += rnd.gauss(0, 1.5)
            if age > (22 if no_drop == 2 else 14):
                stall_at = None
        elif now >= freeze_until:
            roll = max(-120.0, min(120.0, roll + rnd.gauss(0, 2.0)))
            pitch = max(-60.0, min(60.0, pitch + rnd.gauss(0, 0.8) - 0.01 * pitch))
        if rnd.random() < 0.002:
            freeze_until = now + rnd.uniform(1.0, 4.0)
        if rnd.random() < 0.002:
            none_until = now + rnd.uniform(0.1, 3.0)
        if rnd.random() < 0.01:
            yaw = rnd.choice([0.0, -0.0, rnd.uniform(-180, 180)])
        agl = max(-2.0, agl + (0.5 if i < n * 0.7 else -0.9) + rnd.gauss(0, 0.2))
        if kind == "edges" and rnd.random() < 0.02:
            agl = rnd.choice([8.0, 7.999999999999999, 8.000000000000002, -0.0])
        if rnd.random() < 0.003:
            vgsa ^= 1
        agl_s = "N" if rnd.random() < 0.01 else repr(agl)
        if now < none_until:
            L.append("B %r N N %s %r %d" % (now, agl_s, yaw, vgsa))
        else:
            L.append("B %r %r %r %s %r %d" % (now, roll, pitch, agl_s, yaw, vgsa))
        # stalls
        if stall_at is None and rnd.random() < 0.002:
            stall_at = now
            no_drop = rnd.choice([0, 0, 0, 1, 2])
            L.append("S %r" % now)
            if rnd.random() < 0.5:
                L.append("S %r" % (now + 0.4))       # beep + word: one stall
        # DSMA: every ~0.25 s
        if i % 12 == 0:
            margin += rnd.gauss(-0.3 if stall_at is None else -3.0, 2.0)
            if margin < -3 or rnd.random() < 0.01:
                margin = rnd.uniform(20, 45)
            if rnd.random() < 0.1:
                seq += 1
            elif rnd.random() < 0.01:
                seq = max(0, seq - rnd.randint(1, 5))
            if rnd.random() < 0.97:
                tick += 1
            wind = rnd.choice(["absent", "other", "other", "other", "learning"])
            speed = "N" if rnd.random() < 0.05 else repr(margin)
            cue = "N" if rnd.random() < 0.3 else repr(max(0.01, margin) if margin > 0 else -0.01)
            quiet = rnd.choice(["-", "-", "-", "caution_15,caution_10", "caution_15", "stall"])
            L.append("M %r %s %s %s %d %d %s %s %s %s %s" % (
                now, agl_s, rnd.choice(["N", str(tick)]) if kind == "edges" else str(tick),
                rnd.choice(["N", "N", "N", "learning", "other"]), rnd.random() < 0.2, rnd.random() < 0.9,
                "N" if rnd.random() < 0.05 else str(seq), wind, speed, cue, quiet))
        # the player's other moves
        r = rnd.random()
        if r < 0.004:
            L.append("O %r %s" % (now, rnd.choice(WORDS)))
        elif r < 0.006:
            L.append("C %r" % now)
        elif r < 0.009:
            L.append("E %r" % now)
        elif r < 0.0095:
            L.append("R")
        elif r < 0.0098:
            L.append("X")                            # DsmaEvents.reset + the ladder's reset
    with open(out, "w") as f:
        f.write("\n".join(L) + "\n")


# ── the run ────────────────────────────────────────────────────────────────────────────────────────────────────────
def run(vgsa_dir, scn, trace_path):
    VC, SR = load(vgsa_dir)
    lines = []
    emit = lines.append

    def on_note(e):
        emit("N %s %s %s %s" % (e["ev"], e["key"], "None" if e["why"] is None else '"%s"' % e["why"], g(e["t"])))

    dur = {}
    body = []
    for ln in open(scn):
        p = ln.split()
        if p and p[0] == "D":
            dur[p[1]] = float(p[2])
        elif p:
            body.append(p)
    arb = VC.VoiceArbiter(dur, log=on_note)
    cal = VC.VgsaCallouts(None, arbiter=arb)
    rec = SR.StallRecovery()
    ladder = FakeLadder(emit)
    ev = VC.DsmaEvents(ladder=ladder)
    for k in KEYS:
        emit("G %s %s" % (k, g(VC.clip_gain(k))))

    def num(s):
        return None if s == "N" else float(s)

    def state():
        h = "-" if arb.held is None else "%s@%s" % (arb.held["key"], g(arb.held["at"]))
        return "busy=%s held=%s vl=%s,%s rr=%s hard=%d" % (g(arb.busy_until), h, g(arb.voice_last["roll"]),
                                                          g(arb.voice_last["pitch"]), arb.rr_axis, arb.hard)

    def rstate():
        return "rec=%d,%d,%d,%s,%s" % (rec.active(), rec.dropped, rec.count, g(rec.ended_at), rec.ended_why)

    for i, p in enumerate(body):
        c = p[0]
        if c == "W":
            r, pt, y = float(p[1]), float(p[2]), float(p[3])
            due = VC.vario_voice_law(r, pt)
            q = VC.euler_deg_to_quat(r, pt, y)
            e = VC.quat_to_euler_deg(q)
            emit("W %d due=[%s] q=%s e=%s,%s" % (i, ",".join("%s:%s:%s:%s" % (d.axis, d.phrase, g(d.mag), g(VC.voice_gap_s(d.mag)))
                                                      for d in due), ",".join(g(x) for x in q), g(e[0]), g(e[1])))
        elif c == "B":
            now, roll, pitch, agl, yaw, vg = float(p[1]), num(p[2]), num(p[3]), num(p[4]), float(p[5]), p[6] == "1"
            if rec.active():
                rec.update(now, pitch)
            hold = rec.active()
            started = cal.update(roll, pitch, now, agl_m=agl, vgsa_on=vg, yaw_deg=yaw, pitch_hold=hold)
            q = "None" if cal.q is None else ",".join(g(x) for x in cal.q)
            due = ",".join("%s:%s:%s" % (d.axis, d.phrase, g(d.mag)) for d in cal.due)
            emit('B %d gate=%s rp=%s,%s due=[%s] started=[%s] %s %s q=%s why="%s"' % (
                i, cal.gate, g(cal.roll), g(cal.pitch), due, ",".join(k for k, _ in started), state(), rstate(), q,
                cal.gate_why))
        elif c == "S":
            rec.stall(float(p[1]))
            emit("S %d %s" % (i, rstate()))
        elif c == "O":
            ok = arb.offer_dsma(p[2], float(p[1]))
            emit("O %d ok=%d %s" % (i, ok, state()))
        elif c == "C":
            arb.busy_until = float(p[1])
            emit("C %d %s" % (i, state()))
        elif c == "E":
            arb.clip_ended(float(p[1]))
            emit("E %d %s" % (i, state()))
        elif c == "R":
            arb.reset_voice_timing()
            emit("R %d %s" % (i, state()))
        elif c == "X":
            ev.reset()
            emit("X %d" % i)
        elif c == "M":
            now, agl, tick = float(p[1]), num(p[2]), num(p[3])
            wo = {"N": None, "learning": "learning", "other": "learned"}[p[4]]
            out = {}
            if p[7] != "N":
                out["stall_cue"] = {"imminent_seq": int(p[7]), "imminent_why": "test"}
            if p[8] != "absent":
                out["wind_state"] = {"learning": "learning", "other": "learned"}[p[8]]
            if p[9] != "N":
                out["speed_margin_kt"] = float(p[9])
            if p[10] != "N":
                out["cue_margin_kt"] = float(p[10])
            if p[11] != "-":
                out["approach_mode"] = {"quiet_rungs": p[11].split(",")}
            evs = ev.update(out, now, agl, tick=tick, wind_state=wo, buffet=p[5] == "1", voice_on=p[6] == "1")
            emit("M %d ev=[%s] beeps=%d" % (i, ",".join(evs), ev.beeps))
            for e in evs:
                if e.startswith("dsma:"):
                    ok = arb.offer_dsma(e[5:], now)
                    emit("O %d ok=%d %s" % (i, ok, state()))
    with open(trace_path, "w") as f:
        f.write("\n".join(lines) + "\n")


if __name__ == "__main__":
    if sys.argv[1] == "gen":
        gen(sys.argv[2], sys.argv[3], sys.argv[4], sys.argv[5], int(sys.argv[6]))
    elif sys.argv[1] == "py":
        run(sys.argv[2], sys.argv[3], sys.argv[4])
    else:
        sys.exit(__doc__)
