#!/usr/bin/env python3
"""Grade src/gps_input.c with pymavlink: random fixes in, each frame decoded by pymavlink's own MAVLink 2 parser
(CRC, CRC_EXTRA, length, truncation) and every field compared with an independent Python mapping.
   check.py <test binary> [N]       exit 0 = all agree."""
import random, struct, subprocess, sys, datetime
from decimal import Decimal, ROUND_HALF_UP
from pymavlink.dialects.v20 import ardupilotmega as m

BIN, N = sys.argv[1], int(sys.argv[2]) if len(sys.argv) > 2 else 2000
rnd = lambda x: int(Decimal(x).quantize(Decimal(1), rounding=ROUND_HALF_UP))   # C llround: half away from 0
f32 = lambda x: struct.unpack('<f', struct.pack('<f', x))[0]
rng = random.Random(7)


def fix():
    utc = rng.choice([0.0, rng.uniform(1.0e9, 2.2e9)])
    if utc and rng.random() < 0.25:         # within 1.5 s of a GPS week boundary
        utc = rng.randint(1500, 2600) * 604800 + rng.uniform(-1.5, 1.5) + 315964800 - 18
    has_utc = utc != 0.0 or rng.random() < 0.1
    gps_s = utc - 315964800 + 18
    itow = int(round((gps_s % 604800) * 1000)) % (604800 * 1000) if has_utc else rng.randrange(604800 * 1000)
    if has_utc and rng.random() < 0.2:      # a fix a few hundred ms off its own UTC
        itow = (itow + rng.randint(-400, 400)) % (604800 * 1000)
    return dict(itow=itow, fix_type=rng.randint(0, 5), fix_ok=rng.randint(0, 1), sats=rng.randint(0, 40),
                lat=rng.randint(-900000000, 900000000) * 1e-7, lon=rng.randint(-1800000000, 1799999999) * 1e-7,
                alt=rng.randint(-500000, 9000000) / 1000.0, hacc=rng.randint(0, 99999) / 1000.0,
                vacc=rng.randint(0, 99999) / 1000.0, vn=rng.randint(-99999, 99999) / 1000.0,
                ve=rng.randint(-99999, 99999) / 1000.0, vd=rng.randint(-9999, 9999) / 1000.0,
                sacc=rng.randint(0, 9999) / 1000.0, pdop=rng.randint(0, 9999) / 100.0, has_utc=int(has_utc),
                utc=utc, has_dop=rng.randint(0, 1), hdop=rng.randint(0, 9999) / 100.0,
                vdop=rng.randint(0, 9999) / 100.0, mono=rng.uniform(0, 1e5))


def expect(f):
    if f['has_utc']:
        week = rnd((f['utc'] - 315964800 + 18 - f['itow'] / 1000.0) / 604800.0)
        week = week if 0 < week <= 0xffff else 0
    else:
        week = 0
    ft = 1 if not f['fix_ok'] else {2: 2, 3: 3, 4: 3}.get(f['fix_type'], 1)
    return dict(time_usec=rnd((f['utc'] if f['has_utc'] else f['mono']) * 1e6), time_week_ms=f['itow'],
                lat=rnd(f['lat'] * 1e7), lon=rnd(f['lon'] * 1e7), alt=f32(f['alt']),
                hdop=f32(f['hdop'] if f['has_dop'] else f['pdop']), vdop=f32(f['vdop'] if f['has_dop'] else f['pdop']),
                vn=f32(f['vn']), ve=f32(f['ve']), vd=f32(f['vd']), speed_accuracy=f32(f['sacc']),
                horiz_accuracy=f32(f['hacc']), vert_accuracy=f32(f['vacc']), ignore_flags=0, time_week=week,
                gps_id=0, fix_type=ft, satellites_visible=f['sats'], yaw=0)


def decode(hexline):
    mav = m.MAVLink(None)
    mav.robust_parsing = False
    msgs = mav.parse_buffer(bytes.fromhex(hexline)) or []
    return msgs[0] if len(msgs) == 1 else None


def packed(exp, seq):
    mav = m.MAVLink(None, srcSystem=1, srcComponent=220)
    mav.seq = seq
    return bytes(m.MAVLink_gps_input_message(**exp).pack(mav))


def compare(msg, exp, frame=None, seq=None):
    bad = []
    if frame is not None and packed(exp, seq) != frame:
        bad.append('frame bytes differ from pymavlink pack()')
    if msg is None or msg.get_type() != 'GPS_INPUT' or msg.get_srcSystem() != 1 or msg.get_srcComponent() != 220:
        return ['frame not decoded as GPS_INPUT from 1/220']
    for k, v in exp.items():
        got = getattr(msg, k)
        if isinstance(v, float):
            if struct.pack('<f', got) != struct.pack('<f', v):
                bad.append(f'{k}: got {got!r} want {v!r}')
        elif got != v:
            bad.append(f'{k}: got {got!r} want {v!r}')
    return bad


fixes = [fix() for _ in range(N)]
inp = ''.join('%d %d %d %d %.17g %.17g %.17g %.17g %.17g %.17g %.17g %.17g %.17g %.17g %d %.17g %d %.17g %.17g %.17g\n' % (
    f['itow'], f['fix_type'], f['fix_ok'], f['sats'], f['lat'], f['lon'], f['alt'], f['hacc'], f['vacc'], f['vn'],
    f['ve'], f['vd'], f['sacc'], f['pdop'], f['has_utc'], f['utc'], f['has_dop'], f['hdop'], f['vdop'], f['mono'])
    for f in fixes)
out = subprocess.run([BIN, 'fix'], input=inp, capture_output=True, text=True, check=True).stdout.split()
fails = 0
for i, (f, h) in enumerate(zip(fixes, out)):
    bad = compare(decode(h), expect(f), bytes.fromhex(h), i % 256)
    if bad:
        fails += 1
        if fails <= 5:
            print('FAIL', f, bad)
print(f'random fixes: {len(out)} frames, {len(out) - fails} agree, {fails} differ')

# the synthetic F10 through f10_nav_pvt() and the encoder: values from the generator's own definition
syn = subprocess.run([BIN, 'synth'], capture_output=True, text=True, check=True).stdout.split('\n')
sfails = 0
for line in filter(None, syn):
    _, t_us, h = line.split()
    t_us = int(t_us) - int(t_us) % 1000
    utc = datetime.datetime(2026, 1, 1, tzinfo=datetime.timezone.utc) + datetime.timedelta(microseconds=t_us)
    gps = utc - datetime.datetime(1980, 1, 6, tzinfo=datetime.timezone.utc) + datetime.timedelta(seconds=18)
    week, tow_ms = divmod(int(gps.total_seconds() * 1000), 604800 * 1000)
    msg = decode(h)
    want = dict(time_usec=int(utc.timestamp() * 1e6), time_week=week, time_week_ms=tow_ms, lat=123000000,
                lon=456000000, alt=100.0, fix_type=3, satellites_visible=12, hdop=f32(1.2), vdop=f32(1.2),
                horiz_accuracy=f32(0.8), vert_accuracy=f32(1.2), speed_accuracy=f32(0.15), vn=0.0, ve=0.0, vd=0.0)
    bad = compare(msg, want)
    if bad:
        sfails += 1
        print('SYNTH FAIL', t_us, bad)
print(f'synthetic F10: {len(list(filter(None, syn)))} frames, {sfails} differ')
# STATUSTEXT: random printable lines of 0..70 characters (over 50 is truncated: the caller chunks)
texts = []
for _ in range(N // 4):
    s = ''.join(rng.choice('abcdefghijklmnopqrstuvwxyz ABCXYZ0123456789[]:.,%-') for _ in range(rng.randint(0, 70))).strip()
    texts.append((rng.randint(0, 7), rng.choice([0, rng.randint(1, 65535)]), rng.randint(0, 255), s))
tout = subprocess.run([BIN, 'text'], input=''.join(f'{a} {b} {c_} {s}\n' for a, b, c_, s in texts),
                      capture_output=True, text=True, check=True).stdout.split()
tfails = 0
for i, ((sev, tid, cs, s), h) in enumerate(zip(texts, tout)):
    mav = m.MAVLink(None, srcSystem=1, srcComponent=220); mav.seq = i % 256
    want = bytes(m.MAVLink_statustext_message(sev, s[:50].encode(), tid, cs).pack(mav))
    if want != bytes.fromhex(h) or decode(h) is None:
        tfails += 1
        if tfails <= 3:
            print('TEXT FAIL', repr(s), h)
print(f'STATUSTEXT: {len(tout)} frames, {tfails} differ')
sys.exit(1 if fails or sfails or tfails or len(out) != N or len(tout) != len(texts) else 0)
