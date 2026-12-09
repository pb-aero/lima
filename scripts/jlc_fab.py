#!/usr/bin/env python3
"""Generate JLCPCB fabrication + assembly files for one KiCad board, with kicad-cli only (read-only on the design).

usage: /usr/bin/python3 -I scripts/jlc_fab.py kicad/<board> [--variant NAME --drop REF,REF ...]

Writes kicad/<board>/fab/:
  gerbers/      Gerbers (Protel extensions, no X2, soldermask subtracted from silk) + Excellon drill (PTH/NPTH separate, mm)
  <board>-gerbers.zip   the gerbers/ folder zipped for upload (gitignored: rebuild with this script)
  <board>[-NAME]-BOM-JLC.csv   Comment, Designator, Footprint, LCSC Part #  (grouped by value + footprint)
  <board>[-NAME]-CPL-JLC.csv   Designator, Mid X, Mid Y, Layer, Rotation (mm, absolute origin, same as the gerbers)
  <board>-top.png / -bottom.png   renders, for a look at the mask and silk colours
--variant NAME --drop REFS adds a BOM/CPL pair without the listed parts (stand-in for an eeschema variant).
Mounting holes (footprint name contains "MountingHole") are left out of the BOM and CPL: nothing to place.
"""
import csv, io, os, re, subprocess, sys, zipfile, tempfile

CLI = "/Applications/KiCad/KiCad.app/Contents/MacOS/kicad-cli"
LAYERS = "F.Cu,In1.Cu,In2.Cu,B.Cu,F.Paste,B.Paste,F.SilkS,B.SilkS,F.Mask,B.Mask,Edge.Cuts"


def run(*args):
    r = subprocess.run([CLI, *args], capture_output=True, text=True)
    if r.returncode:
        sys.exit(f"kicad-cli {' '.join(args[:3])} failed:\n{r.stdout}\n{r.stderr}")
    return r.stdout


def main():
    a = sys.argv[1:]
    bdir = os.path.abspath(a[0].rstrip("/"))
    name = os.path.basename(bdir)
    variants = {None: set()}
    if "--variant" in a:
        variants[a[a.index("--variant") + 1]] = set(a[a.index("--drop") + 1].split(","))
    pcb, sch = f"{bdir}/{name}.kicad_pcb", f"{bdir}/{name}.kicad_sch"
    out = f"{bdir}/fab"
    gdir = f"{out}/gerbers"
    os.makedirs(gdir, exist_ok=True)
    for f in os.listdir(gdir):
        os.remove(f"{gdir}/{f}")

    run("pcb", "export", "gerbers", "-o", gdir + "/", "-l", LAYERS, "--no-x2", "--subtract-soldermask", "--check-zones", pcb)
    run("pcb", "export", "drill", "-o", gdir + "/", "--format", "excellon", "--excellon-units", "mm",
        "--excellon-separate-th", "--excellon-zeros-format", "decimal", "--drill-origin", "absolute",
        "--generate-map", "--map-format", "gerberx2", pcb)
    with zipfile.ZipFile(f"{out}/{name}-gerbers.zip", "w", zipfile.ZIP_DEFLATED) as z:
        for f in sorted(os.listdir(gdir)):
            z.write(f"{gdir}/{f}", f)

    with tempfile.TemporaryDirectory() as t:
        run("sch", "export", "bom", "-o", f"{t}/bom.csv", "--exclude-dnp",
            "--fields", "Value,Reference,${FOOTPRINT_NAME},LCSC",
            "--labels", "Comment,Designator,Footprint,LCSC Part #",
            "--group-by", "Value,${FOOTPRINT_NAME},LCSC", "--ref-range-delimiter", "", sch)
        bom = list(csv.DictReader(open(f"{t}/bom.csv", encoding="utf-8")))
        run("pcb", "export", "pos", "-o", f"{t}/pos.csv", "--format", "csv", "--units", "mm",
            "--side", "both", "--exclude-dnp", pcb)
        pos = list(csv.DictReader(open(f"{t}/pos.csv", encoding="utf-8")))

    for var, drop in variants.items():
        tag = f"{name}-{var}" if var else name
        rows = []
        for r in bom:
            if "MountingHole" in r["Footprint"]:
                continue
            refs = [x for x in r["Designator"].split(",") if x and x not in drop]
            if refs:
                rows.append({**r, "Designator": ",".join(refs)})
        with open(f"{out}/{tag}-BOM-JLC.csv", "w", newline="", encoding="utf-8") as f:
            w = csv.DictWriter(f, ["Comment", "Designator", "Footprint", "LCSC Part #"])
            w.writeheader(); w.writerows(rows)
        with open(f"{out}/{tag}-CPL-JLC.csv", "w", newline="", encoding="utf-8") as f:
            w = csv.writer(f)
            w.writerow(["Designator", "Mid X", "Mid Y", "Layer", "Rotation"])
            for p in pos:
                if p["Ref"] in drop or "MountingHole" in p["Package"]:
                    continue
                w.writerow([p["Ref"], f"{float(p['PosX']):.4f}mm", f"{float(p['PosY']):.4f}mm",
                            "Top" if p["Side"] == "top" else "Bottom", f"{float(p['Rot']) % 360:g}"])
        print(f"{tag}: BOM {len(rows)} lines / {sum(len(r['Designator'].split(',')) for r in rows)} parts, "
              f"CPL {sum(1 for p in pos if p['Ref'] not in drop and 'MountingHole' not in p['Package'])} placements")

    for side in ("top", "bottom"):
        run("pcb", "render", "-o", f"{out}/{name}-{side}.png", "--side", side, "-w", "1600", "-h", "1200",
            "--quality", "basic", pcb)
    print(f"gerbers: {len(os.listdir(gdir))} files -> {out}/{name}-gerbers.zip")


if __name__ == "__main__":
    main()
