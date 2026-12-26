# EMU-03 harness (in-repo copy of the chain proven by out/emu03/emu03.py, v2).
# External emulator assets are pinned by verification/emulator-lock.json; paths are
# overridable through EXISTOS_EMUGII_ROOT / EXISTOS_REPO / EXISTOS_VERIFY_OUT.
#!/usr/bin/env python3
"""EMU-03: EmuGII headless front-panel capture + QMP key/click injection.

Why: EMU-01/02 only assert serial markers. Visual regressions (panic panel, display
flushes, UI layouts) need the actual LCD frames, and UI flows need key/click input.

Method (all outside the repo; nothing is changed in EmuGII or the firmware):
  1. copy tests/ExistOS/flash.initial.bin -> <run>/flash-injected.bin
  2. write build/System/ExistOS.sys at NAND page 1984 (2 KiB pages), pad tail with 0xFF
  3. boot EmuGii.exe headless (-display none) with a QMP socket
  4. at requested guest-seconds: QMP screendump -> shot-<s>.ppm (raw panel frame)
  5. at requested guest-seconds: QMP input-send-event key / abs+btn click
  6. convert every ppm to png (Pillow), hash frames, scan serial markers
  7. optional V3 gate: pixel-compare frames against a golden set (--golden-set)
Exit code: 0 = at least one frame captured and serial shows a boot marker, else 1/2.
"""
import argparse
import hashlib
import json
import os
import shutil
import socket
import subprocess
import sys
import time

try:
    from PIL import Image, ImageChops
except Exception:  # pragma: no cover
    print("ERROR: Pillow is required (bundled python has it)", file=sys.stderr)
    raise

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
EMUGII_ROOT = os.environ.get("EXISTOS_EMUGII_ROOT", r"D:\tools\existos-dev\EmuGII")
REPO_ROOT_DEFAULT = os.environ.get("EXISTOS_REPO", os.path.dirname(SCRIPT_DIR))
OUT_ROOT_DEFAULT = os.environ.get(
    "EXISTOS_VERIFY_OUT",
    os.path.join(os.path.dirname(REPO_ROOT_DEFAULT), "out", "emu03", "runs"))
GOLDEN_DIR_DEFAULT = os.path.join(SCRIPT_DIR, "golden")
LOCK_PATH = os.path.join(SCRIPT_DIR, "emulator-lock.json")
EMU_EXE = os.path.join(EMUGII_ROOT, "build", "EmuGii", "EmuGii.exe")
FIXTURE = os.path.join(EMUGII_ROOT, "tests", "ExistOS", "flash.initial.bin")
PAGE_SIZE = 2048
SYSTEM_PAGE = 1984
MAGIC = bytes.fromhex("EF E0 5A EF DE AF CD FE")
PANEL_W = 576
PANEL_H = 1152

# PC-keyboard qcodes EmuGii maps onto the HP keypad; extend when a flow needs more.
QCODES = {
    "f1": "f1", "f2": "f2", "f3": "f3", "f4": "f4", "f5": "f5", "f6": "f6",
    "enter": "ret", "ret": "ret", "esc": "esc", "space": "spc", "spc": "spc",
    "up": "up", "down": "down", "left": "left", "right": "right",
    "backspace": "backspace", "tab": "tab",
}


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as fh:
        for chunk in iter(lambda: fh.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def git(repo, *args):
    try:
        return subprocess.run(["git", "-C", repo] + list(args), capture_output=True,
                              text=True, timeout=30).stdout.strip()
    except Exception:
        return ""


def inject(repo, run_dir, sys_path):
    image = os.path.join(run_dir, "flash-injected.bin")
    shutil.copyfile(FIXTURE, image)
    data = open(sys_path, "rb").read()
    off = SYSTEM_PAGE * PAGE_SIZE
    rem = len(data) % PAGE_SIZE
    blob = data if rem == 0 else data + b"\xff" * (PAGE_SIZE - rem)
    with open(image, "r+b") as fh:
        fh.seek(off)
        fh.write(blob)
    with open(image, "rb") as fh:
        fh.seek(off)
        got = fh.read(len(MAGIC))
    info = {
        "sys": sys_path, "sys_bytes": len(data), "sys_sha256": sha256(sys_path),
        "image": image, "image_sha256": sha256(image),
        "fixture": FIXTURE, "fixture_bytes": os.path.getsize(FIXTURE),
        "offset": off, "page": SYSTEM_PAGE, "page_size": PAGE_SIZE,
        "magic": " ".join("%02X" % b for b in got),
        "magic_ok": got == MAGIC,
    }
    if not info["magic_ok"]:
        raise RuntimeError("magic readback mismatch: %s" % info["magic"])
    return info


def qmp_connect(port, timeout=40.0):
    deadline = time.time() + timeout
    err = None
    while time.time() < deadline:
        try:
            sock = socket.create_connection(("127.0.0.1", port), timeout=5.0)
            sock.settimeout(20.0)
            fh = sock.makefile("rwb")
            fh.readline()
            return sock, fh
        except OSError as exc:
            err = exc
            time.sleep(0.4)
    raise RuntimeError("cannot connect QMP :%d (%s)" % (port, err))


def qmp(fh, obj):
    fh.write((json.dumps(obj) + "\n").encode("ascii"))
    fh.flush()
    while True:
        line = fh.readline()
        if not line:
            raise RuntimeError("QMP connection closed")
        msg = json.loads(line.decode("utf-8", "replace"))
        if "return" in msg or "error" in msg:
            return msg


def qmp_check(fh, obj):
    msg = qmp(fh, obj)
    if "error" in msg:
        raise RuntimeError("QMP error %s: %s" % (obj.get("execute"), msg["error"]))
    return msg


def send_key(fh, name, hold=0.18):
    qcode = QCODES.get(name.lower(), name.lower())
    ev = {"type": "key", "data": {"down": True, "key": {"type": "qcode", "data": qcode}}}
    up = {"type": "key", "data": {"down": False, "key": {"type": "qcode", "data": qcode}}}
    qmp_check(fh, {"execute": "input-send-event", "arguments": {"events": [ev]}})
    time.sleep(hold)
    qmp_check(fh, {"execute": "input-send-event", "arguments": {"events": [up]}})


def send_combo(fh, first, second, gap=1.2, hold=0.6):
    """V6: hold `first` down, press `second` `gap` s later, release in reverse order.

    Needed for loader ON-combos (e.g. ON+F5 = Device Maintenance Menu) where the
    prefix key must still be down when the second key arrives.
    """
    q1 = QCODES.get(first.lower(), first.lower())
    q2 = QCODES.get(second.lower(), second.lower())

    def ev(q, down):
        return {"type": "key", "data": {"down": down, "key": {"type": "qcode", "data": q}}}

    qmp_check(fh, {"execute": "input-send-event", "arguments": {"events": [ev(q1, True)]}})
    time.sleep(gap)
    qmp_check(fh, {"execute": "input-send-event", "arguments": {"events": [ev(q2, True)]}})
    time.sleep(hold)
    qmp_check(fh, {"execute": "input-send-event", "arguments": {"events": [ev(q2, False)]}})
    qmp_check(fh, {"execute": "input-send-event", "arguments": {"events": [ev(q1, False)]}})


def to_abs(value):
    v = int(round(value))
    return max(-32768, min(32767, v))


def send_click(fh, x, y, hold_ms=400):
    """Move the absolute pointer to panel pixel (x, y) and click the left button.

    hold_ms must be long enough for the guest keypad scan to sample the press
    (the reference probe uses a 400 ms hold); 80 ms was observed to be too short.
    """
    ax = to_abs(x * 32768.0 / PANEL_W)
    ay = to_abs(y * 32768.0 / PANEL_H)
    qmp_check(fh, {"execute": "input-send-event", "arguments": {"events": [
        {"type": "abs", "data": {"axis": "x", "value": ax}}]}})
    qmp_check(fh, {"execute": "input-send-event", "arguments": {"events": [
        {"type": "abs", "data": {"axis": "y", "value": ay}}]}})
    time.sleep(0.05)
    for down in (True, False):
        qmp_check(fh, {"execute": "input-send-event", "arguments": {"events": [
            {"type": "btn", "data": {"down": down, "button": "left"}}]}})
        time.sleep(hold_ms / 1000.0 if down else 0.08)


def parse_schedule(spec):
    """'20,f2@45,click:188:587@60' -> [(20,'shot',None), (45,'key','f2'), (60,'click',(188,587))]

    Syntax: bare number = screenshot at that second; '<key>@<sec>' = press a PC key;
    'click:X:Y@<sec>' = move+click on the panel at (X,Y) panel px; 'shot@<sec>' also works.
    """
    out = []
    for part in [p.strip() for p in spec.split(",") if p.strip()]:
        if "@" not in part:
            out.append((int(part), "shot", None))
            continue
        what, at_raw = part.split("@", 1)
        at = int(at_raw)
        if what == "shot":
            out.append((at, "shot", None))
        elif what.startswith("combo:"):
            k1, k2 = what[6:].split("+")
            out.append((at, "combo", (k1, k2)))
        elif what.startswith("click:"):
            x, y = what[6:].split(":")
            out.append((at, "click", (int(x), int(y))))
        else:
            out.append((at, "key", what))
    return sorted(out)


def parse_crop(spec):
    if not spec:
        return None
    parts = [int(p) for p in spec.split(",")]
    if len(parts) != 4:
        raise SystemExit("ERROR: --diff-crop expects x0,y0,x1,y1")
    return tuple(parts)


def ppm_to_png(ppm, png):
    with Image.open(ppm) as im:
        im.load()
        im.convert("RGB").save(png)
        return im.size


def frame_diff(png_a, png_b, crop=None, threshold=24):
    """Pixel-wise difference between two frames; returns counts and a saved diff image."""
    with Image.open(png_a) as ia, Image.open(png_b) as ib:
        a = ia.convert("RGB")
        b = ib.convert("RGB")
        if a.size != b.size:
            return {"ok": False, "error": "size mismatch %s vs %s" % (a.size, b.size)}
        if crop:
            a = a.crop(crop)
            b = b.crop(crop)
        diff = ImageChops.difference(a, b).convert("L")
        hist = diff.histogram()
        changed = sum(hist[threshold + 1:])
        total = a.size[0] * a.size[1]
    return {"changed_pixels": changed, "total_pixels": total,
            "ratio": (changed / float(total)) if total else 1.0}


def compare_golden(shots, golden_dir, set_name, update, max_ratio, crop, threshold):
    """V3 gate: compare each captured frame with <golden_dir>/<set>/<shot>.png.

    Missing golden frames are written when --update-golden (or when absent on a
    first run) and reported as 'saved'; frames that are compared must stay within
    max_ratio changed pixels or the run fails.
    """
    gdir = os.path.join(golden_dir, set_name)
    os.makedirs(gdir, exist_ok=True)
    rows = []
    ok = True
    for s in shots:
        if "png" not in s:
            continue
        name = "shot-%03d.png" % s["t"]
        gp = os.path.join(gdir, name)
        if not os.path.isfile(gp):
            if update:
                shutil.copyfile(s["png"], gp)
                rows.append({"t": s["t"], "golden": gp, "status": "saved",
                             "frame_sha256": s.get("png_sha256")})
            else:
                # V3b: never seed a golden set implicitly (transient/prompt frames poison it)
                rows.append({"t": s["t"], "golden": gp, "status": "missing"})
            continue
        if update:
            shutil.copyfile(s["png"], gp)
            rows.append({"t": s["t"], "golden": gp, "status": "saved",
                         "frame_sha256": s.get("png_sha256")})
            continue
        d = frame_diff(gp, s["png"], crop=crop, threshold=threshold)
        if "error" in d:
            rows.append({"t": s["t"], "golden": gp, "status": "error",
                         "error": d["error"]})
            ok = False
            continue
        passed = d["ratio"] <= max_ratio
        rows.append({"t": s["t"], "golden": gp,
                     "status": "match" if passed else "mismatch",
                     "changed_pixels": d["changed_pixels"],
                     "total_pixels": d["total_pixels"],
                     "ratio": round(d["ratio"], 6),
                     "max_ratio": max_ratio})
        if not passed:
            ok = False
    return {"set": set_name, "dir": gdir, "ok": ok, "frames": rows,
            "crop": list(crop) if crop else None, "max_ratio": max_ratio}


def check_lock():
    """Check external emulator assets against verification/emulator-lock.json.

    The NAND fixture layout is part of the contract (page index/size, magic, size),
    so a fixture mismatch is fatal; an EmuGii.exe hash mismatch is only a warning
    because the launcher may be rebuilt from the same pinned sources.
    """
    if not os.path.isfile(LOCK_PATH):
        print("WARN: %s missing; skipping emulator lock check" % LOCK_PATH, file=sys.stderr)
        return True
    with open(LOCK_PATH, "r", encoding="utf-8") as fh:
        lock = json.load(fh)
    ok = True
    want = lock.get("fixture", {})
    if not os.path.isfile(FIXTURE):
        print("ERROR: NAND fixture missing: %s" % FIXTURE, file=sys.stderr)
        return False
    got_bytes = os.path.getsize(FIXTURE)
    got_sha = sha256(FIXTURE)
    if want.get("bytes") != got_bytes or want.get("sha256") != got_sha:
        print("ERROR: NAND fixture mismatch: %s is %d B sha256=%s, lock expects %s B sha256=%s"
              % (FIXTURE, got_bytes, got_sha, want.get("bytes"), want.get("sha256")),
              file=sys.stderr)
        ok = False
    want_exe = (lock.get("launcher") or {}).get("sha256")
    if want_exe and os.path.isfile(EMU_EXE) and sha256(EMU_EXE) != want_exe:
        print("WARN: EmuGii.exe sha256 differs from lock (rebuilt?): %s" % EMU_EXE,
              file=sys.stderr)
    return ok

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--repo", default=REPO_ROOT_DEFAULT)
    ap.add_argument("--tag", default=time.strftime("emu03-%H%M%S"))
    ap.add_argument("--out-root", default=OUT_ROOT_DEFAULT)
    ap.add_argument("--sys", default="")
    ap.add_argument("--rom", default="")
    ap.add_argument("--seconds", type=int, default=120)
    ap.add_argument("--schedule", default="20,45,75,100",
                    help="comma list: <s> = screenshot, key@<s>, click:X:Y@<s>")
    ap.add_argument("--qmp-port", type=int, default=43435)
    ap.add_argument("--no-inject", action="store_true")
    ap.add_argument("--display", default="none", help="QEMU display backend (none|sdl|gtk)")
    # V1: click injection timing
    ap.add_argument("--click-hold-ms", type=int, default=400,
                    help="left-button hold in ms for click: actions (default 400)")
    ap.add_argument("--combo-gap-ms", type=int, default=1200,
                    help="opt-in: gap in ms between the first and second key of a combo: action (default 1200)")
    ap.add_argument("--key-hold-ms", type=int, default=180,
                    help="key press hold in ms for key@/key actions (default 180)")
    # V3: golden frame gate
    ap.add_argument("--golden-dir", default=GOLDEN_DIR_DEFAULT,
                    help="root directory of golden frame sets (default out\\emu03\\golden)")
    ap.add_argument("--golden-set", default="",
                    help="golden set name to compare against; empty disables the gate")
    ap.add_argument("--update-golden", action="store_true",
                    help="(re)write the golden frames from this run instead of comparing")
    ap.add_argument("--max-diff-ratio", type=float, default=0.005,
                    help="max changed-pixel ratio allowed for a golden match (default 0.005)")
    ap.add_argument("--diff-threshold", type=int, default=24,
                    help="per-pixel luminance delta counted as a change (default 24)")
    ap.add_argument("--diff-crop", default="",
                    help="optional x0,y0,x1,y1 crop for the diff, e.g. '0,0,576,440'")
    ap.add_argument("--diff-ref", default="",
                    help="optional golden image filename (e.g. shot-200.png) compared with every shot; reports ratios only and never changes the verdict")
    # V6: opt-in serial evidence gate (default: no extra gate, verdict unchanged).
    ap.add_argument("--expect-marker", action="append", default=[], metavar="TEXT=N",
                    help="opt-in: require at least N occurrences of TEXT in serial.log (N defaults to 1); may be repeated")
    args = ap.parse_args()

    if not check_lock():
        return 2

    sys_path = args.sys or os.path.join(args.repo, "build", "System", "ExistOS.sys")
    rom = args.rom or os.path.join(args.repo, "build", "OSLoader", "rom.bin")
    run_dir = os.path.join(args.out_root, args.tag)
    os.makedirs(run_dir, exist_ok=True)

    # Parse the schedule BEFORE launching anything: an invalid spec must not leave a
    # stray emulator holding serial.log (learned the hard way).
    schedule = parse_schedule(args.schedule)
    crop = parse_crop(args.diff_crop)
    pending = {}
    for at, kind, payload in schedule:
        pending.setdefault(at, []).append((kind, payload))

    result = {
        "tag": args.tag, "emu03_version": 2, "repo": args.repo,
        "git_head": git(args.repo, "rev-parse", "--short", "HEAD"),
        "git_dirty": bool(git(args.repo, "status", "--porcelain=v1")),
        "inject": None, "run": None, "shots": [], "actions": [],
        "markers": {}, "expect": None, "golden": None, "refdiff": None, "verdict": "FAIL", "exit_code": 1,
        "artifacts": {"run_dir": run_dir},
    }

    if not (os.path.isfile(EMU_EXE) and os.path.isfile(rom) and os.path.isfile(sys_path)):
        print("ERROR: missing emulator/rom/sys", file=sys.stderr)
        return 2

    if args.no_inject:
        image = os.path.join(args.out_root, "flash-injected.bin")
        if not os.path.isfile(image):
            print("ERROR: --no-inject but %s not found" % image, file=sys.stderr)
            return 2
    else:
        try:
            result["inject"] = inject(args.repo, run_dir, sys_path)
        except Exception as exc:
            print("ERROR: inject failed: %s" % exc, file=sys.stderr)
            return 2
        image = result["inject"]["image"]

    serial = os.path.join(run_dir, "serial.log")
    stderr = os.path.join(run_dir, "qemu.stderr.log")
    for p in (serial, stderr):
        if os.path.exists(p):
            os.remove(p)

    emu_args = [
        "-M", "stmp3770",
        "-bios", rom,
        "-drive", "file=%s,if=none,format=raw,snapshot=on" % image.replace("\\", "/"),
        "-display", args.display,
        "-monitor", "none",
        "-serial", "stdio",
        "-qmp", "tcp:127.0.0.1:%d,server=on,wait=off" % args.qmp_port,
    ]
    env = dict(os.environ)
    prepend = os.environ.get("EXISTOS_PATH_PREPEND", r"C:\msys64\mingw64\bin")
    env["PATH"] = (prepend + ";" + env.get("PATH", "")) if prepend else env.get("PATH", "")
    t0 = time.time()
    with open(serial, "wb") as so, open(stderr, "wb") as se:
        proc = subprocess.Popen([EMU_EXE] + emu_args, cwd=run_dir, stdin=subprocess.DEVNULL,
                                stdout=so, stderr=se, env=env)

    shots = []
    try:
        sock, fh = qmp_connect(args.qmp_port)
        qmp_check(fh, {"execute": "qmp_capabilities"})
        done = set()
        while True:
            elapsed = time.time() - t0
            if elapsed >= args.seconds or proc.poll() is not None:
                break
            for at in sorted(pending):
                if at in done or elapsed < at:
                    continue
                done.add(at)
                for kind, payload in pending[at]:
                    try:
                        if kind == "shot":
                            ppm = os.path.join(run_dir, "shot-%03d.ppm" % at)
                            qmp_check(fh, {"execute": "screendump",
                                           "arguments": {"filename": ppm.replace("\\", "/")}})
                            shots.append((at, ppm))
                        elif kind == "combo":
                            send_combo(fh, payload[0], payload[1],
                                       gap=args.combo_gap_ms / 1000.0,
                                       hold=args.key_hold_ms / 1000.0)
                            result["actions"].append({"t": at, "type": "combo",
                                                      "keys": list(payload),
                                                      "gap_ms": args.combo_gap_ms})
                        elif kind == "key":
                            send_key(fh, payload, hold=args.key_hold_ms / 1000.0)
                            result["actions"].append({"t": at, "type": "key", "key": payload})
                        elif kind == "click":
                            send_click(fh, payload[0], payload[1], args.click_hold_ms)
                            result["actions"].append({"t": at, "type": "click",
                                                      "x": payload[0], "y": payload[1],
                                                      "hold_ms": args.click_hold_ms})
                    except Exception as exc:
                        result["actions"].append({"t": at, "type": kind, "error": str(exc)})
            time.sleep(0.2)
        try:
            fh.close()
            sock.close()
        except Exception:
            pass
    finally:
        subprocess.run(["taskkill", "/PID", str(proc.pid), "/T", "/F"],
                       capture_output=True)
        try:
            proc.wait(timeout=10)
        except Exception:
            pass

    # convert frames, keep content hashes to spot repeated/blank panels
    for at, ppm in shots:
        png = ppm[:-4] + ".png"
        try:
            with Image.open(ppm) as im:
                im.load()
                im.convert("RGB").save(png)
                w, h = im.size
            result["shots"].append({"t": at, "ppm": ppm, "png": png, "w": w, "h": h,
                                    "ppm_sha256": sha256(ppm), "png_sha256": sha256(png)})
            result["artifacts"].setdefault("frames", []).append(png)
        except Exception as exc:
            result["shots"].append({"t": at, "ppm": ppm, "error": str(exc)})

    text = ""
    if os.path.isfile(serial):
        text = open(serial, "rb").read().decode("utf-8", "replace")
    markers = {
        "Booting...": text.count("Booting..."),
        "System Booting...": text.count("System Booting..."),
        "SYSTEM STATUS": text.count("SYSTEM STATUS"),
        "Virtual Memory Enable.": text.count("Virtual Memory Enable."),
        "System Panic": text.count("System Panic"),
        "Access Invalid Address": text.count("Access Invalid Address"),
        "MTD Waiting Timeout": text.count("MTD Waiting Timeout"),
        "psense compare ERROR": text.count("psense compare ERROR"),
        "No System Installed": text.count("No System Installed"),
        "Boot Interrupted": text.count("Boot Interrupted"),
    }
    result["markers"] = markers
    # V6: opt-in serial evidence assertions (empty list keeps the legacy verdict).
    expect_rows = []
    for spec in args.expect_marker:
        name, sep, num = spec.rpartition("=")
        if not sep:
            name, want = spec, 1
        else:
            try:
                want = int(num)
            except ValueError:
                print("ERROR: --expect-marker wants TEXT=N, got %r" % spec, file=sys.stderr)
                return 2
        got = text.count(name)
        expect_rows.append({"marker": name, "min": want, "got": got, "ok": got >= want})
    if expect_rows:
        result["expect"] = expect_rows
    result["run"] = {
        "serial": serial, "stderr": stderr, "seconds": args.seconds,
        "serial_lines": len([ln for ln in text.splitlines() if ln.strip()]),
        "stderr_bytes": os.path.getsize(stderr) if os.path.isfile(stderr) else 0,
        "killed_alive": proc.poll() is None,
    }

    golden_ok = True
    if args.golden_set:
        result["golden"] = compare_golden(result["shots"], args.golden_dir,
                                          args.golden_set, args.update_golden,
                                          args.max_diff_ratio, crop,
                                          args.diff_threshold)
        golden_ok = result["golden"]["ok"]

    # opts: compare every shot against one reference frame (per-cycle visual gate helper)
    if args.diff_ref and args.golden_set:
        ref = os.path.join(args.golden_dir, args.golden_set, args.diff_ref)
        rows = []
        if os.path.isfile(ref):
            for s in result["shots"]:
                if "png" not in s:
                    continue
                d = frame_diff(ref, s["png"], crop=crop, threshold=args.diff_threshold)
                if "error" in d:
                    rows.append({"t": s["t"], "status": "error", "error": d["error"]})
                else:
                    rows.append({"t": s["t"],
                                 "changed_pixels": d["changed_pixels"],
                                 "total_pixels": d["total_pixels"],
                                 "ratio": round(d["ratio"], 6),
                                 "max_ratio": args.max_diff_ratio,
                                 "match": d["ratio"] <= args.max_diff_ratio})
        result["refdiff"] = {"ref": ref, "frames": rows,
                            "crop": list(crop) if crop else None}

    expect_ok = all(row["ok"] for row in expect_rows)
    ok = (len([s for s in result["shots"] if "png" in s]) >= 1
          and expect_ok
          and markers["Booting..."] >= 1
          and markers["System Panic"] == 0
          and markers["Access Invalid Address"] == 0
          and markers["No System Installed"] == 0
          and golden_ok)
    result["verdict"] = "PASS" if ok else "FAIL"
    result["exit_code"] = 0 if ok else 1
    with open(os.path.join(run_dir, "result.json"), "w", encoding="utf-8") as fh2:
        json.dump(result, fh2, indent=2, ensure_ascii=False)

    print("tag=%s head=%s dirty=%s verdict=%s" % (
        args.tag, result["git_head"], result["git_dirty"], result["verdict"]))
    print("serial_lines=%d shots=%d actions=%d" % (
        result["run"]["serial_lines"], len(result["shots"]), len(result["actions"])))
    if result["shots"]:
        print("frame sizes=%s" % ", ".join("%dx%d" % (s["w"], s["h"])
                                           for s in result["shots"] if "w" in s))
        print("distinct_frames=%d" % len({s["png_sha256"] for s in result["shots"]
                                          if "png_sha256" in s}))
    if result["golden"]:
        g = result["golden"]
        print("golden set=%s ok=%s frames=%d crop=%s max_ratio=%s" % (
            g["set"], g["ok"], len(g["frames"]), g["crop"], g["max_ratio"]))
        for row in g["frames"]:
            if row["status"] == "saved":
                print("  t=%03d saved golden %s" % (row["t"], os.path.basename(row["golden"])))
            elif row["status"] in ("match", "mismatch"):
                print("  t=%03d %s ratio=%.4f (changed=%d/%d)" % (
                    row["t"], row["status"], row["ratio"],
                    row["changed_pixels"], row["total_pixels"]))
            else:
                print("  t=%03d %s" % (row["t"], row.get("error", row["status"])))
    if result["refdiff"]:
        rd = result["refdiff"]
        print("refdiff ref=%s crop=%s" % (os.path.basename(rd["ref"]), rd["crop"]))
        for row in rd["frames"]:
            if row.get("status") == "error":
                print("  t=%03d error %s" % (row["t"], row["error"]))
            else:
                print("  t=%03d %s ratio=%.4f (changed=%d/%d)" % (
                    row["t"], "MATCH" if row["match"] else "diff", row["ratio"],
                    row["changed_pixels"], row["total_pixels"]))
    print("markers=" + "; ".join("%s=%d" % (k, v) for k, v in markers.items()))
    if result["expect"]:
        for row in result["expect"]:
            print("  expect %r min=%d got=%d %s" % (
                row["marker"], row["min"], row["got"], "OK" if row["ok"] else "MISSING"))
    print("result_json=%s" % os.path.join(run_dir, "result.json"))
    return result["exit_code"]


if __name__ == "__main__":
    sys.exit(main())