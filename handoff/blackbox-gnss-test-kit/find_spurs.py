"""Narrow spurs in a gnss_scan.py LABEL_spectrum.csv: each point against the median of its +/-2 MHz neighbours
(excluding +/-0.5 MHz), so the band filter's own shape doesn't count as a peak. argv: csv [min_db]"""
import statistics as st
import sys

rows = [l.strip().split(",") for l in open(sys.argv[1]).readlines()[1:]]
thr = float(sys.argv[2]) if len(sys.argv) > 2 else 4.0
for blk in sorted({r[1] for r in rows}):
    f = [float(r[0]) for r in rows if r[1] == blk]
    v = [float(r[2]) for r in rows if r[1] == blk]
    hits = []
    for i in range(8, len(v) - 8):
        nb = [v[j] for j in range(i - 8, i + 9) if abs(j - i) > 2]
        d = v[i] - st.median(nb)
        if d >= thr and v[i] >= v[i - 1] and v[i] >= v[i + 1]:
            hits.append((f[i], v[i], d))
    print(f"block {blk}: {len(hits)} narrow peaks >= {thr} dB")
    for fr, val, d in sorted(hits, key=lambda h: -h[2]):
        print(f"  {fr:9.3f} MHz  {val:5.1f} dB  +{d:4.1f} over neighbours")
