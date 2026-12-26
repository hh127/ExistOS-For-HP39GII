#!/usr/bin/env python3
r"""EMU-01/EMU-02 gate: joint boot of rom.bin + ExistOS.sys, serial asserts, JSON result.

Why: EMU-01 originally proved the full loader+system chain by hand; EMU-02 wrapped it in
one command with a machine-readable verdict so every later change can reuse it. This is
the in-repo copy of that proven chain (previously only present outside the repository in
out/emu02/emu02.ps1), with the external emulator pinned by verification/emulator-lock.json.

Pipeline
  1. provenance  git head / dirty flag of the firmware repository
  2. build       optional (--skip-build): cmake configure + build into <repo>/build
  3. inject      copy the EmuGII NAND fixture, write <sys> at NAND page 1984 (2 KiB pages),
                 pad the tail with 0xFF and read the header magic back
  4. run         qemu-system-arm -M stmp3770 -bios <rom.bin> with the injected image,
                 bounded by --seconds (hard timeout, process tree killed)
  5. assert      count guest markers from the serial log and compute PASS/FAIL
  6. emit        <out-root>/<tag>/{serial.log,serial.log.stderr.txt,build.log,result.json}

Exit codes: 0 = PASS, 1 = assert FAIL, 2 = setup/build/inject/environment error.

Environment (all optional)
  EXISTOS_EMUGII_ROOT   EmuGII checkout (default D:\tools\existos-dev\EmuGII)
  EXISTOS_REPO          firmware repository root (default: parent of this script's directory)
  EXISTOS_VERIFY_OUT    artifact root (default <repo parent>/out/emu02/runs)
  EXISTOS_PATH_PREPEND  ';'-separated PATH entries for cmake/make/gcc/qemu dependencies
  EXISTOS_CMAKE         cmake executable (default: cmake on PATH)
  EXISTOS_MAKE          make executable for the 'Unix Makefiles' generator (default: make)

Examples
  python verification/emugii_gate.py --tag emu02-local --seconds 90
  python verification/emugii_gate.py --skip-build --tag emu02-final --seconds 90
  python verification/emugii_gate.py --check-env
"""
import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import threading
import time

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
EMUGII_ROOT = os.environ.get("EXISTOS_EMUGII_ROOT", r"D:\tools\existos-dev\EmuGII")
REPO_DEFAULT = os.environ.get("EXISTOS_REPO", os.path.dirname(SCRIPT_DIR))
OUT_ROOT_DEFAULT = os.environ.get(
    "EXISTOS_VERIFY_OUT",
    os.path.join(os.path.dirname(REPO_DEFAULT), "out", "emu02", "runs"))
LOCK_PATH = os.path.join(SCRIPT_DIR, "emulator-lock.json")
PATH_PREPEND = os.environ.get("EXISTOS_PATH_PREPEND", "")

DEFAULT_FIXTURE = os.path.join(EMUGII_ROOT, "tests", "ExistOS", "flash.initial.bin")
DEFAULT_QEMU = os.path.join(EMUGII_ROOT, "build", "qemu", "build", "qemu-system-arm.exe")

MAGIC = bytes.fromhex("EF E0 5A EF DE AF CD FE")
FIXTURE_BYTES = 134217728  # 128 MiB NAND image shipped by EmuGII
MARKERS = [
    "Booting...",
    "System Booting...",
    "SYSTEM STATUS",
    "Virtual Memory Enable.",
    "System Panic",
    "Access Invalid Address",
    "MTD Waiting Timeout",
    "psense compare ERROR",
    "No System Installed",
    "Boot Interrupted",
]

# EMU-PROFILE (--profile): opt-in, additive A/B evidence only. The flag changes
# how the serial stream is collected (piped, so each line keeps its arrival
# time) and never touches the gate checks, so default runs stay byte-identical.
PROFILE_MILESTONES = MARKERS[:4]
PROFILE_FREQ_RE = re.compile(r"^(HCLK|CPU) Freq:\s*(\d+) MHz")
PROFILE_TICK_RE = re.compile(r"TickGen:(\d+) TickSkip:(\d+)")


def now_iso():
    return time.strftime("%Y-%m-%dT%H:%M:%S")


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


def child_env():
    env = dict(os.environ)
    if PATH_PREPEND:
        env["PATH"] = PATH_PREPEND + ";" + env.get("PATH", "")
    return env


def check_lock(fixture, qemu, strict=False):
    """Validate external emulator assets against verification/emulator-lock.json.

    The NAND fixture layout is a contract (size, page index/size, magic) so a fixture
    mismatch aborts the run. The qemu binary hash is recorded for traceability only:
    it may be rebuilt from the pinned sources and then legitimately differ.
    """
    info = {"lock": LOCK_PATH, "fixture_sha256": None, "qemu_version": None,
            "warnings": [], "errors": []}
    if not os.path.isfile(LOCK_PATH):
        info["warnings"].append("lock file missing: %s" % LOCK_PATH)
        return info
    with open(LOCK_PATH, "r", encoding="utf-8") as fh:
        lock = json.load(fh)
    want = lock.get("fixture", {})
    if not os.path.isfile(fixture):
        info["errors"].append("NAND fixture missing: %s" % fixture)
        return info
    got_bytes = os.path.getsize(fixture)
    got_sha = sha256(fixture)
    info["fixture_sha256"] = got_sha
    if want.get("bytes") != got_bytes or want.get("sha256") != got_sha:
        info["errors"].append(
            "NAND fixture mismatch: %s is %d B sha256=%s, lock expects %s B sha256=%s"
            % (fixture, got_bytes, got_sha, want.get("bytes"), want.get("sha256")))
    if os.path.isfile(qemu):
        try:
            ver = subprocess.run([qemu, "--version"], capture_output=True, text=True,
                                 timeout=30, env=child_env()).stdout.strip().splitlines()
            info["qemu_version"] = ver[0] if ver else ""
        except Exception as exc:
            info["warnings"].append("cannot query qemu version: %s" % exc)
        want_ver = (lock.get("qemu") or {}).get("version", "")
        if want_ver and info["qemu_version"] and want_ver not in info["qemu_version"]:
            (info["errors"] if strict else info["warnings"]).append(
                "qemu version %r does not contain pinned %r"
                % (info["qemu_version"], want_ver))
    return info


def run_build(repo, build_dir, log_path, jobs):
    """Configure (if needed) and build; returns dict(ok, exit, errors, warnings, seconds)."""
    cmake = os.environ.get("EXISTOS_CMAKE", "cmake")
    make = os.environ.get("EXISTOS_MAKE", "make")
    t0 = time.time()
    out = []
    code = 0
    try:
        if not os.path.isfile(os.path.join(build_dir, "CMakeCache.txt")):
            cfg = [cmake, "-S", repo, "-B", build_dir, "-G", "Unix Makefiles",
                   "-DCMAKE_MAKE_PROGRAM=" + make,
                   "-DCMAKE_TOOLCHAIN_FILE=" + os.path.join(repo, "toolchain.cmake"),
                   "-DCMAKE_BUILD_TYPE=Release"]
            p = subprocess.run(cfg, capture_output=True, text=True, env=child_env())
            out.append(p.stdout)
            out.append(p.stderr)
            if p.returncode != 0:
                code = p.returncode
        if code == 0:
            p = subprocess.run([cmake, "--build", build_dir, "--parallel", str(jobs)],
                               capture_output=True, text=True, env=child_env())
            out.append(p.stdout)
            out.append(p.stderr)
            code = p.returncode
    except Exception as exc:
        out.append("build exception: %s\n" % exc)
        code = -1
    text = "".join(out)
    with open(log_path, "w", encoding="utf-8", errors="replace", newline="\n") as fh:
        fh.write(text)
    warnings = text.count("warning:")
    errors = text.count("error:")
    return {"ok": code == 0 and errors == 0, "exit": code, "errors": errors,
            "warnings": warnings, "log": log_path,
            "seconds": int(time.time() - t0)}


def inject(fixture, sys_path, run_dir, system_page, page_size):
    if os.path.getsize(fixture) != FIXTURE_BYTES:
        raise RuntimeError("unexpected fixture size %d (expected %d)"
                           % (os.path.getsize(fixture), FIXTURE_BYTES))
    image = os.path.join(run_dir, "flash-injected.bin")
    shutil.copyfile(fixture, image)
    data = open(sys_path, "rb").read()
    off = system_page * page_size
    rem = len(data) % page_size
    blob = data if rem == 0 else data + b"\xff" * (page_size - rem)
    with open(image, "r+b") as fh:
        fh.seek(off)
        fh.write(blob)
    with open(image, "rb") as fh:
        fh.seek(off)
        got = fh.read(len(MAGIC))
    magic = " ".join("%02X" % b for b in got)
    if got != MAGIC:
        raise RuntimeError("injected magic mismatch: %s" % magic)
    return {"fixture": fixture, "fixture_bytes": os.path.getsize(fixture),
            "sys": sys_path, "sys_bytes": len(data), "sys_sha256": sha256(sys_path),
            "image": image, "image_sha256": sha256(image),
            "offset": off, "page": system_page, "page_size": page_size, "magic": magic}


def kill_tree(proc):
    if proc.poll() is not None:
        return
    try:
        if os.name == "nt":
            subprocess.run(["taskkill", "/PID", str(proc.pid), "/T", "/F"],
                           capture_output=True, timeout=30)
        if proc.poll() is None:
            proc.kill()
    except Exception:
        try:
            proc.kill()
        except Exception:
            pass
    try:
        proc.wait(timeout=10)
    except Exception:
        pass


def emu_run_profile(args, serial, err_path, seconds):
    """EMU-PROFILE run: serial is piped so each line keeps its arrival time."""
    t0 = time.time()
    timeline = []
    with open(err_path, "wb") as se:
        proc = subprocess.Popen(args, stdout=subprocess.PIPE, stderr=se,
                                stdin=subprocess.DEVNULL, env=child_env())
        fd = proc.stdout.fileno()

        def reader():
            pending = bytearray()
            while True:
                chunk = os.read(fd, 4096)
                if not chunk:
                    break
                pending.extend(chunk)
                while True:
                    idx = pending.find(b"\n")
                    if idx < 0:
                        break
                    timeline.append((time.time() - t0, bytes(pending[:idx + 1])))
                    del pending[:idx + 1]
            if pending:
                timeline.append((time.time() - t0, bytes(pending)))

        worker = threading.Thread(target=reader)
        worker.start()
        alive = True
        try:
            proc.wait(timeout=seconds)
            alive = False
        except subprocess.TimeoutExpired:
            kill_tree(proc)
        worker.join(timeout=10)
        elapsed = time.time() - t0
        proc.stdout.close()
    with open(serial, "wb") as so:
        for _, chunk in timeline:
            so.write(chunk)
    err_bytes = os.path.getsize(err_path) if os.path.isfile(err_path) else 0
    return {"log": serial, "stderr": err_path, "seconds": int(elapsed),
            "killed_alive": alive, "serial_lines": len(timeline),
            "stderr_bytes": err_bytes, "exit_code": proc.returncode,
            "profile": build_profile(timeline, elapsed)}

def emu_run(qemu, rom, image, serial, seconds, profile=False):
    err_path = serial + ".stderr.txt"
    for p in (serial, err_path):
        if os.path.exists(p):
            os.remove(p)
    args = [qemu, "-M", "stmp3770", "-bios", rom,
            "-drive", "file=%s,if=none,format=raw,snapshot=on" % image.replace("\\", "/"),
            "-display", "none", "-monitor", "none", "-serial", "stdio"]
    t0 = time.time()
    if profile:
        return emu_run_profile(args, serial, err_path, seconds)
    with open(serial, "wb") as so, open(err_path, "wb") as se:
        proc = subprocess.Popen(args, stdout=so, stderr=se, stdin=subprocess.DEVNULL,
                                env=child_env())
        alive = True
        try:
            proc.wait(timeout=seconds)
            alive = False
        except subprocess.TimeoutExpired:
            kill_tree(proc)
        elapsed = time.time() - t0
    lines = 0
    if os.path.isfile(serial):
        with open(serial, "rb") as fh:
            lines = len(fh.read().decode("utf-8", "replace").splitlines())
    err_bytes = os.path.getsize(err_path) if os.path.isfile(err_path) else 0
    return {"log": serial, "stderr": err_path, "seconds": int(elapsed),
            "killed_alive": alive, "serial_lines": lines, "stderr_bytes": err_bytes,
            "exit_code": proc.returncode}


def read_serial(path):
    if not os.path.isfile(path):
        return ""
    with open(path, "rb") as fh:
        return fh.read().decode("utf-8", "replace")


def count_markers(text):
    return {k: text.count(k) for k in MARKERS}

def build_profile(timeline, elapsed):
    """Summarise the (timestamp, raw line) timeline captured by emu_run_profile."""
    milestones = {}
    freqs = []
    ticks = []
    for t, raw in timeline:
        line = raw.decode("utf-8", "replace").strip()
        for marker in PROFILE_MILESTONES:
            if marker in line and marker not in milestones:
                milestones[marker] = round(t, 3)
        match = PROFILE_FREQ_RE.search(line)
        if match:
            freqs.append({"t": round(t, 3), "clk": match.group(1),
                          "mhz": int(match.group(2))})
        match = PROFILE_TICK_RE.search(line)
        if match:
            ticks.append({"t": round(t, 3), "tickgen": int(match.group(1)),
                          "tickskip": int(match.group(2))})
    tick = None
    if len(ticks) >= 2:
        first, last = ticks[0], ticks[-1]
        span = last["t"] - first["t"]
        if span > 0:
            tick = {"first": first, "last": last, "span_s": round(span, 3),
                    "tick_rate_hz": round((last["tickgen"] - first["tickgen"]) / span, 3)}
    return {"seconds": round(elapsed, 3),
            "serial_lines": len(timeline),
            "lines_per_second": round(len(timeline) / elapsed, 3) if elapsed > 0 else None,
            "milestones": milestones,
            "freq": freqs,
            "tick": tick}


def emit(result, run_dir):
    with open(os.path.join(run_dir, "result.json"), "w", encoding="utf-8", newline="\n") as fh:
        json.dump(result, fh, indent=2, ensure_ascii=False)
        fh.write("\n")
    print("RESULT " + json.dumps(result, ensure_ascii=False, separators=(",", ":")))


def fail(result, run_dir, code, step, message):
    result[step] = {"ok": False, "error": message}
    result["verdict"] = "FAIL"
    result["exit_code"] = code
    result["finished_at"] = now_iso()
    print("ERROR: %s" % message, file=sys.stderr)
    emit(result, run_dir)
    return code


def main():
    ap = argparse.ArgumentParser(description="EMU-01/02 joint boot gate")
    ap.add_argument("--repo", default=REPO_DEFAULT)
    ap.add_argument("--tag", default=time.strftime("emu02-%Y%m%d-%H%M%S"))
    ap.add_argument("--out-root", default=OUT_ROOT_DEFAULT)
    ap.add_argument("--fixture", default=DEFAULT_FIXTURE)
    ap.add_argument("--qemu", default=DEFAULT_QEMU)
    ap.add_argument("--rom", default="")
    ap.add_argument("--sys", default="")
    ap.add_argument("--baseline-rom", default="")
    ap.add_argument("--baseline-sys", default="")
    ap.add_argument("--skip-build", action="store_true")
    ap.add_argument("--build-dir", default="")
    ap.add_argument("--jobs", type=int, default=8)
    ap.add_argument("--seconds", type=int, default=90)
    ap.add_argument("--expected-warnings", type=int, default=9)
    ap.add_argument("--system-page", type=int, default=1984)
    ap.add_argument("--page-size", type=int, default=2048)
    ap.add_argument("--check-env", action="store_true",
                    help="only resolve and validate the environment, print JSON")
    ap.add_argument("--strict-lock", action="store_true",
                    help="treat a qemu version mismatch as an error")
    ap.add_argument("--profile", action="store_true",
                    help="EMU-PROFILE: capture boot/frequency timeline (A/B evidence only)")
    args = ap.parse_args()

    repo = os.path.abspath(args.repo)
    build_dir = os.path.abspath(args.build_dir or os.path.join(repo, "build"))
    rom = args.rom or os.path.join(build_dir, "OSLoader", "rom.bin")
    sys_path = args.sys or os.path.join(build_dir, "System", "ExistOS.sys")

    lock = check_lock(args.fixture, args.qemu, strict=args.strict_lock)
    for w in lock["warnings"]:
        print("WARN: " + w, file=sys.stderr)
    if lock["errors"]:
        for e in lock["errors"]:
            print("ERROR: " + e, file=sys.stderr)
        return 2
    if args.check_env:
        print(json.dumps({
            "repo": repo, "build_dir": build_dir, "rom": rom, "sys": sys_path,
            "fixture": args.fixture, "qemu": args.qemu, "qemu_version": lock["qemu_version"],
            "fixture_sha256": lock["fixture_sha256"], "lock": lock["lock"],
            "rom_exists": os.path.isfile(rom), "sys_exists": os.path.isfile(sys_path),
            "qemu_exists": os.path.isfile(args.qemu),
            "cmake": os.environ.get("EXISTOS_CMAKE", "cmake")}, indent=2))
        return 0 if (os.path.isfile(args.qemu) and os.path.isfile(args.fixture)) else 2

    run_dir = os.path.join(args.out_root, args.tag)
    os.makedirs(run_dir, exist_ok=True)
    result = {
        "tag": args.tag, "gate": "EMU-01/02", "emugii_gate_version": 1,
        "finished_at": now_iso(), "repo": repo,
        "git_head": git(repo, "rev-parse", "--short", "HEAD"),
        "git_dirty": bool(git(repo, "status", "--porcelain=v1")),
        "build": None, "inject": None, "run": None, "markers": None, "checks": None,
        "verdict": "FAIL", "exit_code": 1, "baseline": None, "profile": None,
        "lock": lock, "artifacts": {"run_dir": run_dir},
    }

    if not args.skip_build:
        print("== build (%s)" % repo)
        build = run_build(repo, build_dir, os.path.join(run_dir, "build.log"), args.jobs)
        build["expected_warnings"] = args.expected_warnings
        result["build"] = build
        if not build["ok"]:
            return fail(result, run_dir, 2, "build",
                        "build failed (exit %s, %d error lines)" % (build["exit"], build["errors"]))
        if build["warnings"] > args.expected_warnings:
            return fail(result, run_dir, 2, "build",
                        "warning count %d exceeds expected %d"
                        % (build["warnings"], args.expected_warnings))
    else:
        print("== build skipped (--skip-build)")

    print("== inject")
    try:
        result["inject"] = inject(args.fixture, sys_path, run_dir,
                                  args.system_page, args.page_size)
    except Exception as exc:
        return fail(result, run_dir, 2, "inject", "inject failed: %s" % exc)
    if not os.path.isfile(rom):
        return fail(result, run_dir, 2, "inject", "rom not found: %s" % rom)

    print("== run (%ds)" % args.seconds)
    serial = os.path.join(run_dir, "serial.log")
    result["run"] = emu_run(args.qemu, rom, result["inject"]["image"], serial, args.seconds,
                            profile=args.profile)
    result["markers"] = count_markers(read_serial(serial))
    result["artifacts"]["serial_log"] = serial
    result["artifacts"]["stderr_log"] = serial + ".stderr.txt"
    result["profile"] = (result["run"] or {}).get("profile")
    if args.profile:
        profile_path = os.path.join(run_dir, "profile.json")
        with open(profile_path, "w", encoding="utf-8", newline="\n") as fh:
            json.dump(result["profile"], fh, indent=2, ensure_ascii=False)
            fh.write("\n")
        result["artifacts"]["profile_json"] = profile_path

    if args.baseline_rom and args.baseline_sys:
        print("== baseline run (A/B)")
        try:
            b_image = os.path.join(run_dir, "flash-baseline.bin")
            shutil.copyfile(args.fixture, b_image)
            bdata = open(args.baseline_sys, "rb").read()
            off = args.system_page * args.page_size
            rem = len(bdata) % args.page_size
            blob = bdata if rem == 0 else bdata + b"\xff" * (args.page_size - rem)
            with open(b_image, "r+b") as fh:
                fh.seek(off)
                fh.write(blob)
            b_serial = os.path.join(run_dir, "serial-baseline.log")
            b_run = emu_run(args.qemu, args.baseline_rom, b_image, b_serial, args.seconds,
                            profile=args.profile)
            result["baseline"] = {
                "rom": args.baseline_rom, "sys": args.baseline_sys,
                "sys_bytes": len(bdata), "sys_sha256": sha256(args.baseline_sys),
                "run": b_run, "markers": count_markers(read_serial(b_serial))}
            if args.profile and b_run.get("profile"):
                b_profile = os.path.join(run_dir, "profile-baseline.json")
                with open(b_profile, "w", encoding="utf-8", newline="\n") as fh:
                    json.dump(b_run["profile"], fh, indent=2, ensure_ascii=False)
                    fh.write("\n")
                result["artifacts"]["baseline_profile_json"] = b_profile
            result["artifacts"]["baseline_serial_log"] = b_serial
        except Exception as exc:
            result["baseline"] = {"ok": False, "error": str(exc)}

    print("== assert")
    m = result["markers"]
    checks = {
        "booting": m["Booting..."] >= 1,
        "sys_booting": m["System Booting..."] >= 1,
        "status": m["SYSTEM STATUS"] >= 1,
        "vm_enable": m["Virtual Memory Enable."] >= 1,
        "no_panic": m["System Panic"] == 0,
        "no_access_invalid": m["Access Invalid Address"] == 0,
        "no_timeout": m["MTD Waiting Timeout"] == 0,
        "no_psense": m["psense compare ERROR"] == 0,
        "no_nosystem": m["No System Installed"] == 0,
        "no_interrupt": m["Boot Interrupted"] == 0,
        "rom_present": os.path.isfile(rom),
    }
    result["checks"] = checks
    passed = all(checks.values())
    result["verdict"] = "PASS" if passed else "FAIL"
    result["exit_code"] = 0 if passed else 1
    result["finished_at"] = now_iso()

    print("== summary")
    print("tag=%s head=%s dirty=%s verdict=%s"
          % (args.tag, result["git_head"], result["git_dirty"], result["verdict"]))
    print("serial_lines=%d Booting=%d SystemBooting=%d STATUS=%d vmEnable=%d"
          % (result["run"]["serial_lines"], m["Booting..."], m["System Booting..."],
             m["SYSTEM STATUS"], m["Virtual Memory Enable."]))
    print("panic=%d timeout=%d psense=%d noSystem=%d interrupted=%d"
          % (m["System Panic"], m["MTD Waiting Timeout"], m["psense compare ERROR"],
             m["No System Installed"], m["Boot Interrupted"]))
    if args.profile:
        print("PROFILE " + json.dumps(result["profile"], ensure_ascii=False,
                                     separators=(",", ":")))
    print("result_json=" + os.path.join(run_dir, "result.json"))
    emit(result, run_dir)
    return result["exit_code"]


if __name__ == "__main__":
    sys.exit(main())
