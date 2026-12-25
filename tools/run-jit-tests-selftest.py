#!/usr/bin/env python3
"""Self-test of run-jit-tests.py without qemu or the real ARM64 binary.

Runs on both Windows and Linux using a small Python Catch2 v2.13.10 simulator
and verifies every failure reason, every exit code (0, 1, 2), Catch2 filter
escaping, --list-test-names-only exit-code handling (including the 255 cap),
--min-cases, --out per-case logs, --qemu shlex splitting, and direct execution.
"""

from __future__ import annotations

import importlib.util
import json
import os
from pathlib import Path
import re
import signal
import subprocess
import sys
import tempfile
import time

RUNNER = Path(__file__).resolve().parent / "run-jit-tests.py"
SUMMARY_RE = re.compile(r"^JIT: (\d+) cases, (\d+) passed, (\d+) failed in (\d+) s$")
PROGRESS_RE = re.compile(r"^JIT: (\d+)/(\d+) cases done, (\d+) failed$")


# Embedded Catch2 v2.13.10 simulator driven by a JSON scenario file in FAKE_CATCH_CONFIG.
FAKE_CATCH_SCRIPT = r'''#!/usr/bin/env python3
import json
import os
import signal
import subprocess
import sys
import time


def parse_catch2_quoted_name(arg):
    """Minimal port of Catch2 v2.13.10 TestSpecParser for a single filter arg."""
    mode = "none"
    last_mode = "none"
    exclusion = False
    pattern = []
    escape_positions = []

    for c in arg.strip():
        if mode != "escaped" and c == "\\":
            last_mode = mode
            mode = "escaped"
            escape_positions.append(len(pattern))
            pattern.append(c)
            continue
        if mode != "escaped" and c == ",":
            if mode in ("quoted", "tag"):
                return None, "invalid"
            break
        if mode == "none":
            if c == " ":
                continue
            if c == "~":
                exclusion = True
                continue
            if c == "[":
                mode = "tag"
                continue
            if c == '"':
                mode = "quoted"
                continue
            mode = "name"
            pattern.append(c)
        elif mode == "escaped":
            mode = last_mode
            pattern.append(c)
        elif mode == "quoted":
            if c == '"':
                mode = "none"
                break
            pattern.append(c)
        elif mode == "tag":
            if c == "]":
                mode = "none"
                break
            pattern.append(c)
        else:
            if c == "[":
                mode = "tag"
                continue
            pattern.append(c)

    chars = list(pattern)
    for i, pos in enumerate(escape_positions):
        del chars[pos - i]
    token = "".join(chars)
    if token.startswith("exclude:"):
        exclusion = True
        token = token[8:]
    if exclusion:
        return None, "excluded"
    return token.lower().strip(), "name"


def main():
    cfg = json.loads(open(os.environ["FAKE_CATCH_CONFIG"], encoding="utf-8").read())
    args = sys.argv[1:]

    if "--list-test-names-only" in args:
        filters = [a for a in args if a != "--list-test-names-only"]
        mode = cfg.get("list_mode", "normal")
        if mode == "invalid_arg":
            sys.stderr.write("\nError(s) in input:\n  Unrecognised token: --bad\n\n")
            return 255
        if mode == "startup_error":
            sys.stderr.write("Errors occurred during startup!\n  duplicate test\n")
            return 1
        if mode == "crash":
            sys.stderr.write("qemu: uncaught target signal 11 (Segmentation fault) - core dumped\n")
            return 139
        if mode == "posix_signal" and os.name != "nt":
            os.kill(os.getpid(), signal.SIGABRT)
            return 134
        if mode == "timeout":
            time.sleep(5.0)
            return 0
        if mode == "exit_zero":
            for c in cfg["cases"]:
                print(c["name"])
            return 0
        if mode == "blank_line":
            print("A")
            print("")
            print("B")
            return 2
        if mode == "duplicates":
            print("DUP")
            print("DUP")
            return 2

        matched = []
        for c in cfg["cases"]:
            if not filters:
                matched.append(c)
                continue
            ok = False
            for f in filters:
                if f.startswith("[") and f.endswith("]"):
                    if f[1:-1] in c.get("tags", []):
                        ok = True
                elif f.endswith("*"):
                    if c["name"].startswith(f[:-1]):
                        ok = True
                elif c["name"] == f:
                    ok = True
            if ok:
                matched.append(c)

        for c in matched:
            name = c["name"]
            if name.startswith("#"):
                print(f'"{name}"')
            else:
                print(name)
        return min(255, len(matched))

    # Single-case execution path.
    warn_no_tests = False
    positional = []
    i = 0
    while i < len(args):
        a = args[i]
        if a in ("-w", "--warn") and i + 1 < len(args):
            if args[i + 1] == "NoTests":
                warn_no_tests = True
            i += 2
            continue
        positional.append(a)
        i += 1

    if not positional:
        sys.stderr.write("Error(s) in input:\n  missing filter\n")
        return 255

    raw_filter = positional[0]
    parsed, kind = parse_catch2_quoted_name(raw_filter)
    if kind == "invalid":
        print(f"Invalid Filter: {raw_filter}")
        print("=" * 79)
        print("No tests ran")
        return 0

    case = None
    if kind == "name":
        for c in cfg["cases"]:
            if c["name"].lower().strip() == parsed:
                case = c
                break

    if case is None:
        print(f"Filters: {raw_filter}")
        print(f"No test cases matched '{raw_filter}'")
        print("=" * 79)
        print("No tests ran")
        return 2 if warn_no_tests else 0

    behavior = case.get("behavior", "pass")
    if behavior == "pass":
        print("running " + case["name"])
        print("=" * 79)
        print("All tests passed (3 assertions in 1 test case)")
        return 0
    if behavior == "slow_pass":
        time.sleep(float(case.get("sleep", 0.5)))
        print("=" * 79)
        print("All tests passed (1 assertion in 1 test case)")
        return 0
    if behavior == "pass_no_assertions":
        print("=" * 79)
        print("test cases: 1 | 1 passed")
        print("assertions: - none -")
        return 0
    if behavior == "pass_nonzero_exit":
        code = int(case.get("exit_code", 1))
        print("running " + case["name"])
        print("=" * 79)
        print("All tests passed (3 assertions in 1 test case)")
        return code
    if behavior == "fail":
        code = int(case.get("exit_code", 1))
        print(f"FAILED: {case['name']} expected 1 == 2")
        sys.stderr.write(f"stderr detail for {case['name']}\n")
        print("=" * 79)
        print("test cases: 1 | 1 failed")
        print(f"assertions: {code} | {code} failed")
        return min(255, code)
    if behavior == "fail_exit0":
        print(f"FAILED: {case['name']} reported failure with exit 0")
        print("=" * 79)
        print("test cases: 1 | 1 failed")
        print("assertions: 1 | 1 failed")
        return 0
    if behavior == "crash_qemu":
        sig = int(case.get("signal", 11))
        print(f"starting {case['name']} before crash")
        sys.stderr.write(f"qemu: uncaught target signal {sig} (Segmentation fault) - core dumped\n")
        return 128 + sig
    if behavior == "crash_128":
        sig = int(case.get("signal", 6))
        print(f"starting {case['name']} before abort")
        return 128 + sig
    if behavior == "crash_posix_signal":
        sig = int(case.get("signal", signal.SIGABRT))
        print(f"starting {case['name']} before real signal", flush=True)
        if os.name != "nt":
            os.kill(os.getpid(), sig)
        sys.stderr.write(f"qemu: uncaught target signal {sig} (Aborted)\n")
        return 128 + sig
    if behavior == "timeout":
        print(f"hanging in {case['name']}", flush=True)
        time.sleep(float(case.get("sleep", 5.0)))
        return 0
    if behavior == "timeout_grandchild":
        sleep_s = float(case.get("sleep", 30.0))
        gc = subprocess.Popen(
            [sys.executable, "-c", f"import time; time.sleep({sleep_s})"],
        )
        pid_file = case.get("pid_file")
        if pid_file:
            with open(pid_file, "w", encoding="utf-8") as fh:
                fh.write(str(gc.pid))
                fh.flush()
        print(f"spawned grandchild {gc.pid} in {case['name']}", flush=True)
        if case.get("parent_exits"):
            return 0
        time.sleep(sleep_s)
        return 0
    if behavior == "no_match":
        print(f"Filters: {raw_filter}")
        print(f"No test cases matched '{raw_filter}'")
        print("=" * 79)
        print("No tests ran")
        return 2 if warn_no_tests else 0
    if behavior == "invalid_filter_exit0":
        print(f"Invalid Filter: {raw_filter}")
        print("=" * 79)
        print("No tests ran")
        return 0
    if behavior == "silent_exit0":
        print("exiting early without Catch2 summary")
        return 0
    return 1


if __name__ == "__main__":
    sys.exit(main())
'''


def load_runner_module():
    spec = importlib.util.spec_from_file_location("run_jit_tests", RUNNER)
    assert spec is not None and spec.loader is not None
    mod = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = mod
    spec.loader.exec_module(mod)
    return mod


def qemu_python_arg() -> str:
    # Use POSIX slashes so shlex.split(..., posix=True) works on Windows too.
    return f'"{Path(sys.executable).as_posix()}" -u'


def run_cli(
    args: list[str],
    config: dict | None = None,
    tmpdir: Path | None = None,
    timeout: float | None = None,
) -> subprocess.CompletedProcess[str]:
    env = os.environ.copy()
    if config is not None:
        assert tmpdir is not None
        cfg_path = tmpdir / "scenario.json"
        cfg_path.write_text(json.dumps(config), encoding="utf-8")
        env["FAKE_CATCH_CONFIG"] = str(cfg_path)
    return subprocess.run(
        [sys.executable, str(RUNNER), *args],
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        env=env,
        timeout=timeout,
        check=False,
    )


def make_fake_exe(tmpdir: Path) -> Path:
    exe = tmpdir / "fake-catch.py"
    exe.write_text(FAKE_CATCH_SCRIPT, encoding="utf-8")
    if os.name != "nt":
        exe.chmod(0o755)
    return exe


def test_all_pass_and_special_names(tmpdir: Path) -> list[str]:
    exe = make_fake_exe(tmpdir)
    out_dir = tmpdir / "out-pass"
    cases = [
        {"name": "ADD_I8", "tags": ["instr"], "behavior": "pass"},
        {"name": "SMOKE_NO_ASSERT", "tags": ["instr"], "behavior": "pass_no_assertions"},
        {"name": "vec, add [v128]", "tags": ["vector"], "behavior": "pass"},
        {"name": 'quote "a" \\ b', "tags": ["edge"], "behavior": "pass"},
        {"name": "#hash_prefix", "tags": ["edge"], "behavior": "pass"},
        {"name": "-dash ~tilde", "tags": ["edge"], "behavior": "pass"},
        {"name": "exclude:literal_name", "tags": ["edge"], "behavior": "pass"},
    ]
    res = run_cli(
        [
            "--exe", str(exe),
            "--qemu", qemu_python_arg(),
            "--jobs", "3",
            "--out", str(out_dir),
        ],
        {"cases": cases},
        tmpdir,
    )
    errs = []
    if res.returncode != 0:
        errs.append(f"all-pass expected exit 0, got {res.returncode}\n{res.stdout}\n{res.stderr}")
    lines = res.stdout.strip().splitlines()
    if len(lines) != 1 or not SUMMARY_RE.match(lines[-1]):
        errs.append(f"all-pass unexpected output lines: {lines!r}")
    else:
        m = SUMMARY_RE.match(lines[-1])
        assert m is not None
        if (int(m.group(1)), int(m.group(2)), int(m.group(3))) != (len(cases), len(cases), 0):
            errs.append(f"all-pass wrong summary counts: {lines[-1]!r}")
    if out_dir.exists() and list(out_dir.iterdir()):
        errs.append(f"all-pass should not create failure logs, found {list(out_dir.iterdir())}")
    return errs


def test_listing_255_cap_and_filters(tmpdir: Path) -> list[str]:
    exe = make_fake_exe(tmpdir)
    cases = [
        {"name": f"CASE_{i:03d}", "tags": ["batch"] if i < 3 else ["rest"], "behavior": "pass"}
        for i in range(260)
    ]
    errs = []
    # 260 listed cases -> Catch2 v2 returns exit 255; --min-cases 261 fails fast with exit 1
    # (proving exit 255 for 260 cases was accepted as a valid listing, not exit 2).
    res_cap = run_cli(
        [
            "--exe", str(exe),
            "--qemu", qemu_python_arg(),
            "--min-cases", "261",
        ],
        {"cases": cases},
        tmpdir,
    )
    if res_cap.returncode != 1 or "260" not in res_cap.stdout:
        errs.append(
            f"255-cap listing expected exit 1 on --min-cases 261, got {res_cap.returncode}\n"
            f"{res_cap.stdout}\n{res_cap.stderr}"
        )

    # Filter forwarding: "[batch]" narrows 260 cases to 3 and runs only those 3.
    res_flt = run_cli(
        [
            "--exe", str(exe),
            "--qemu", qemu_python_arg(),
            "--jobs", "2",
            "[batch]",
        ],
        {"cases": cases},
        tmpdir,
    )
    if res_flt.returncode != 0:
        errs.append(f"filtered run expected exit 0, got {res_flt.returncode}\n{res_flt.stdout}\n{res_flt.stderr}")
    last = res_flt.stdout.strip().splitlines()[-1] if res_flt.stdout.strip() else ""
    if not last.startswith("JIT: 3 cases, 3 passed, 0 failed in "):
        errs.append(f"filtered run wrong summary: {last!r}")
    return errs


def test_every_failure_reason_and_out_logs(tmpdir: Path) -> list[str]:
    exe = make_fake_exe(tmpdir)
    out_dir = tmpdir / "out-failures"
    cases = [
        {"name": "OK_CASE", "behavior": "pass"},
        {"name": "FAIL_ASSERT", "behavior": "fail", "exit_code": 1},
        # Exit 0 with a Catch2 failed summary must still fail.
        {"name": "FAIL_SUMMARY_EXIT_0", "behavior": "fail_exit0"},
        # All tests passed summary with a non-zero exit code must still fail.
        {"name": "PASS_NONZERO_EXIT", "behavior": "pass_nonzero_exit", "exit_code": 1},
        # Exit 2 with 2 failed assertions must NOT be misclassified as did-not-run.
        {"name": "FAIL_EXIT_2", "behavior": "fail", "exit_code": 2},
        # Exit 139 with 139 failed assertions must NOT be misclassified as SIGSEGV.
        {"name": "FAIL_EXIT_139", "behavior": "fail", "exit_code": 139},
        {"name": "CRASH_SEGV_QEMU", "behavior": "crash_qemu", "signal": 11},
        {"name": "CRASH_ABRT_128", "behavior": "crash_128", "signal": 6},
        {"name": "CRASH_REAL_SIG", "behavior": "crash_posix_signal", "signal": 6},
        {"name": "HANG_CASE", "behavior": "timeout", "sleep": 5.0},
        {"name": "NO_MATCH_CASE", "behavior": "no_match"},
        {"name": "INVALID_FILTER_0", "behavior": "invalid_filter_exit0"},
        {"name": "SILENT_EXIT_0", "behavior": "silent_exit0"},
        # Filename sanitization collision check ("coll/a" and "coll:a" -> both "coll_a").
        {"name": "coll/a", "behavior": "fail", "exit_code": 1},
        {"name": "coll:a", "behavior": "fail", "exit_code": 1},
    ]
    res = run_cli(
        [
            "--exe", str(exe),
            "--qemu", qemu_python_arg(),
            "--jobs", "4",
            "--timeout", "0.6",
            "--out", str(out_dir),
        ],
        {"cases": cases},
        tmpdir,
    )
    errs = []
    if res.returncode != 1:
        errs.append(f"mixed failures expected exit 1, got {res.returncode}\n{res.stdout}\n{res.stderr}")

    lines = res.stdout.strip().splitlines()
    expected_failures = len(cases) - 1
    if len(lines) != expected_failures + 1:
        errs.append(f"expected {expected_failures + 1} output lines, got {len(lines)}:\n{res.stdout}")
        return errs

    by_line = "\n".join(lines[:-1])
    if "OK_CASE" in by_line:
        errs.append("passing case OK_CASE should not appear in failure lines")

    expected_patterns = [
        ("FAIL_ASSERT", r"FAIL_ASSERT: failed \(exit 1\)"),
        ("FAIL_SUMMARY_EXIT_0", r"FAIL_SUMMARY_EXIT_0: failed \(reported failure despite exit 0\)"),
        ("PASS_NONZERO_EXIT", r"PASS_NONZERO_EXIT: failed \(exit 1\)"),
        ("FAIL_EXIT_2", r"FAIL_EXIT_2: failed \(exit 2\)"),
        ("FAIL_EXIT_139", r"FAIL_EXIT_139: failed \(exit 139\)"),
        ("CRASH_SEGV_QEMU", r"CRASH_SEGV_QEMU: crashed \(SIGSEGV\)"),
        ("CRASH_ABRT_128", r"CRASH_ABRT_128: crashed \(SIGABRT\)"),
        ("CRASH_REAL_SIG", r"CRASH_REAL_SIG: crashed \(SIGABRT\)"),
        ("HANG_CASE", r"HANG_CASE: timeout \(0\.6 s\)"),
        ("NO_MATCH_CASE", r"NO_MATCH_CASE: did not run"),
        ("INVALID_FILTER_0", r"INVALID_FILTER_0: did not run"),
        ("SILENT_EXIT_0", r"SILENT_EXIT_0: did not run"),
        ("coll/a", r"coll/a: failed \(exit 1\)"),
        ("coll:a", r"coll:a: failed \(exit 1\)"),
    ]
    for label, pat in expected_patterns:
        if not re.search(pat, by_line):
            errs.append(f"missing expected failure line for {label} (pattern {pat}):\n{by_line}")

    m = SUMMARY_RE.match(lines[-1])
    if not m or (int(m.group(1)), int(m.group(2)), int(m.group(3))) != (len(cases), 1, expected_failures):
        errs.append(f"wrong summary line: {lines[-1]!r}")

    log_files = sorted(out_dir.glob("*.log"))
    if len(log_files) != expected_failures:
        errs.append(
            f"expected {expected_failures} log files in --out, got {len(log_files)}: "
            f"{[p.name for p in log_files]}"
        )
    else:
        fail_log = (out_dir / "FAIL_ASSERT.log").read_text(encoding="utf-8")
        if "FAILED: FAIL_ASSERT expected 1 == 2" not in fail_log or "stderr detail for FAIL_ASSERT" not in fail_log:
            errs.append(f"FAIL_ASSERT.log missing full stdout/stderr:\n{fail_log}")
        segv_log = (out_dir / "CRASH_SEGV_QEMU.log").read_text(encoding="utf-8")
        if "uncaught target signal 11" not in segv_log:
            errs.append(f"CRASH_SEGV_QEMU.log missing qemu stderr:\n{segv_log}")
        if (out_dir / "OK_CASE.log").exists():
            errs.append("OK_CASE.log should not exist")
    return errs


def test_min_cases(tmpdir: Path) -> list[str]:
    exe = make_fake_exe(tmpdir)
    errs = []
    # 0 cases with default --min-cases 1 -> exit 1
    res_empty = run_cli(
        ["--exe", str(exe), "--qemu", qemu_python_arg()],
        {"cases": []},
        tmpdir,
    )
    if res_empty.returncode != 1:
        errs.append(f"0 cases with default --min-cases expected exit 1, got {res_empty.returncode}")

    # 0 cases with --min-cases 0 -> exit 0
    res_zero_ok = run_cli(
        ["--exe", str(exe), "--qemu", qemu_python_arg(), "--min-cases", "0"],
        {"cases": []},
        tmpdir,
    )
    if res_zero_ok.returncode != 0:
        errs.append(f"0 cases with --min-cases 0 expected exit 0, got {res_zero_ok.returncode}")
    return errs


def test_empty_qemu_direct_exec(tmpdir: Path) -> list[str]:
    exe = make_fake_exe(tmpdir)
    if os.name == "nt":
        direct = tmpdir / "direct-catch.cmd"
        direct.write_text(f'@"{sys.executable}" "{exe}" %*\r\n', encoding="utf-8")
    else:
        direct = tmpdir / "direct-catch.py"
        direct.write_text(f"#!{sys.executable}\n" + FAKE_CATCH_SCRIPT.split("\n", 1)[1], encoding="utf-8")
        direct.chmod(0o755)

    res = run_cli(
        ["--exe", str(direct), "--qemu", ""],
        {"cases": [{"name": "DIRECT_PASS", "behavior": "pass"}]},
        tmpdir,
    )
    if res.returncode != 0:
        return [f"direct exec (--qemu '') expected exit 0, got {res.returncode}\n{res.stdout}\n{res.stderr}"]
    last = res.stdout.strip().splitlines()[-1] if res.stdout.strip() else ""
    if not last.startswith("JIT: 1 cases, 1 passed, 0 failed in "):
        return [f"direct exec unexpected summary: {last!r}"]
    return []


def test_exit_code_2_errors(tmpdir: Path) -> list[str]:
    exe = make_fake_exe(tmpdir)
    not_a_dir = tmpdir / "existing-file"
    not_a_dir.write_text("x", encoding="utf-8")

    scenarios: list[tuple[str, list[str], dict | None]] = [
        ("missing --exe", ["--exe", str(tmpdir / "does-not-exist"), "--qemu", ""], None),
        ("--exe is directory", ["--exe", str(tmpdir), "--qemu", ""], None),
        ("missing --qemu", ["--exe", str(exe), "--qemu", "definitely-missing-qemu-binary-xyz"], None),
        ("malformed --qemu", ["--exe", str(exe), "--qemu", 'qemu "unclosed'], None),
        ("invalid --jobs", ["--exe", str(exe), "--qemu", "", "--jobs", "0"], None),
        ("invalid --timeout", ["--exe", str(exe), "--qemu", "", "--timeout", "0"], None),
        ("invalid --min-cases", ["--exe", str(exe), "--qemu", "", "--min-cases", "-1"], None),
        ("--out is file", ["--exe", str(exe), "--qemu", qemu_python_arg(), "--out", str(not_a_dir)],
         {"cases": [{"name": "A", "behavior": "pass"}]}),
        ("listing invalid arg", ["--exe", str(exe), "--qemu", qemu_python_arg()],
         {"cases": [], "list_mode": "invalid_arg"}),
        ("listing startup error", ["--exe", str(exe), "--qemu", qemu_python_arg()],
         {"cases": [], "list_mode": "startup_error"}),
        ("listing crash", ["--exe", str(exe), "--qemu", qemu_python_arg()],
         {"cases": [], "list_mode": "crash"}),
        ("listing timeout", ["--exe", str(exe), "--qemu", qemu_python_arg(), "--timeout", "0.3"],
         {"cases": [], "list_mode": "timeout"}),
        ("listing non-Catch2 exit 0", ["--exe", str(exe), "--qemu", qemu_python_arg()],
         {"cases": [{"name": "A", "behavior": "pass"}], "list_mode": "exit_zero"}),
        ("listing blank line", ["--exe", str(exe), "--qemu", qemu_python_arg()],
         {"cases": [], "list_mode": "blank_line"}),
        ("listing duplicate names", ["--exe", str(exe), "--qemu", qemu_python_arg()],
         {"cases": [], "list_mode": "duplicates"}),
    ]
    if os.name != "nt":
        scenarios.append((
            "listing posix signal",
            ["--exe", str(exe), "--qemu", qemu_python_arg()],
            {"cases": [], "list_mode": "posix_signal"},
        ))

    errs = []
    for label, cli_args, cfg in scenarios:
        res = run_cli(cli_args, cfg, tmpdir)
        combined = res.stdout + res.stderr
        if res.returncode != 2:
            errs.append(f"{label}: expected exit 2, got {res.returncode}\n{combined}")
        elif "Traceback (most recent call last)" in combined:
            errs.append(f"{label}: printed a Python traceback:\n{combined}")
        elif not combined.strip():
            errs.append(f"{label}: produced no error message")
    return errs


def test_unit_helpers() -> list[str]:
    mod = load_runner_module()
    errs = []

    # Verify POSIX negative returncodes even when running selftest on Windows.
    for sig, expected_name in ((11, "SIGSEGV"), (6, "SIGABRT"), (4, "SIGILL"), (7, "SIGBUS"), (8, "SIGFPE"), (9, "SIGKILL")):
        status, reason = mod.classify_result(-sig, "", "")
        if status != "crashed" or expected_name not in reason:
            errs.append(f"classify_result(-{sig}) -> {(status, reason)!r}, expected crashed ({expected_name})")

    # Teardown crash after Catch2 already printed All tests passed must still be crashed.
    status, reason = mod.classify_result(
        -11,
        "All tests passed (1 assertion in 1 test case)\n",
        "",
    )
    if status != "crashed" or "SIGSEGV" not in reason:
        errs.append(f"teardown crash misclassified as {(status, reason)!r}")

    # Filter escaping checks.
    filter_cases = {
        "ADD_I8": '"ADD_I8"',
        "a, b": '"a\\, b"',
        'x "y" \\ z': '"x \\"y\\" \\\\ z"',
        "exclude:foo": '"Exclude:foo"',
        "#hash": '"#hash"',
    }
    for raw, expected in filter_cases.items():
        got = mod.name_to_filter(raw)
        if got != expected:
            errs.append(f"name_to_filter({raw!r}) = {got!r}, expected {expected!r}")

    if mod.parse_listed_name('"#hash"') != "#hash":
        errs.append("parse_listed_name failed to unquote '#hash'")
    if mod.parse_listed_name("PLAIN") != "PLAIN":
        errs.append("parse_listed_name altered plain name")
    return errs


def _pid_is_alive_posix(pid: int) -> bool:
    try:
        os.kill(pid, 0)
    except ProcessLookupError:
        return False
    except PermissionError:
        return True
    stat_path = Path(f"/proc/{pid}/stat")
    if stat_path.is_file():
        try:
            stat_text = stat_path.read_text(encoding="utf-8", errors="replace")
            rparen = stat_text.rfind(")")
            if rparen != -1 and stat_text[rparen + 2 : rparen + 3] == "Z":
                return False
        except OSError:
            return False
    return True


def test_timeout_grandchild_pipe(tmpdir: Path) -> list[str]:
    if os.name == "nt":
        return []
    exe = make_fake_exe(tmpdir)
    pid_live = tmpdir / "gc_live.pid"
    pid_orphan = tmpdir / "gc_orphan.pid"
    cases = [
        {
            "name": "HANG_GRANDCHILD_LIVE",
            "behavior": "timeout_grandchild",
            "sleep": 30.0,
            "pid_file": str(pid_live),
            "parent_exits": False,
        },
        {
            "name": "HANG_GRANDCHILD_ORPHAN",
            "behavior": "timeout_grandchild",
            "sleep": 30.0,
            "pid_file": str(pid_orphan),
            "parent_exits": True,
        },
    ]
    t0 = time.monotonic()
    try:
        res = run_cli(
            [
                "--exe", str(exe),
                "--qemu", qemu_python_arg(),
                "--jobs", "2",
                "--timeout", "0.6",
            ],
            {"cases": cases},
            tmpdir,
            timeout=15.0,
        )
    except subprocess.TimeoutExpired:
        for pid_path in (pid_live, pid_orphan):
            if pid_path.is_file():
                try:
                    os.kill(int(pid_path.read_text(encoding="utf-8").strip()), signal.SIGKILL)
                except (OSError, ValueError):
                    pass
        return ["runner hung waiting on grandchild holding pipe"]

    elapsed = time.monotonic() - t0
    errs = []
    if res.returncode != 1:
        errs.append(f"grandchild timeout expected exit 1, got {res.returncode}\n{res.stdout}\n{res.stderr}")
    if elapsed >= 10.0:
        errs.append(f"grandchild timeout took {elapsed:.2f} s (stuck on pipe?)")
    for name in ("HANG_GRANDCHILD_LIVE", "HANG_GRANDCHILD_ORPHAN"):
        if not re.search(rf"{name}: timeout \(0\.6 s\)", res.stdout):
            errs.append(f"missing timeout line for {name}:\n{res.stdout}")

    for label, pid_path in (("live", pid_live), ("orphan", pid_orphan)):
        if not pid_path.is_file():
            errs.append(f"grandchild ({label}) did not write pid file")
            continue
        gc_pid = int(pid_path.read_text(encoding="utf-8").strip())
        deadline = time.monotonic() + 2.0
        while time.monotonic() < deadline and _pid_is_alive_posix(gc_pid):
            time.sleep(0.05)
        if _pid_is_alive_posix(gc_pid):
            try:
                os.kill(gc_pid, signal.SIGKILL)
            except OSError:
                pass
            errs.append(f"grandchild ({label}) pid {gc_pid} survived timeout")
    return errs


def test_progress_and_streaming_failures(tmpdir: Path) -> list[str]:
    exe = make_fake_exe(tmpdir)
    cfg_path = tmpdir / "scenario.json"
    cfg = {
        "cases": [
            {"name": "FAST_FAIL", "behavior": "fail", "exit_code": 1},
            {"name": "SLOW_PASS", "behavior": "slow_pass", "sleep": 1.0},
            {"name": "LAST_PASS", "behavior": "pass"},
        ]
    }
    cfg_path.write_text(json.dumps(cfg), encoding="utf-8")
    env = os.environ.copy()
    env["FAKE_CATCH_CONFIG"] = str(cfg_path)

    bootstrap = (
        "import importlib.util, sys; "
        "spec = importlib.util.spec_from_file_location('run_jit_tests', sys.argv[1]); "
        "mod = importlib.util.module_from_spec(spec); "
        "sys.modules[spec.name] = mod; "
        "spec.loader.exec_module(mod); "
        "mod.PROGRESS_INTERVAL = 0.25; "
        "sys.exit(mod.main(sys.argv[2:]))"
    )
    cmd = [
        sys.executable,
        "-u",
        "-c",
        bootstrap,
        str(RUNNER),
        "--exe",
        str(exe),
        "--qemu",
        qemu_python_arg(),
        "--jobs",
        "1",
    ]
    proc = subprocess.Popen(
        cmd,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        encoding="utf-8",
        errors="replace",
        env=env,
        bufsize=1,
    )
    assert proc.stdout is not None and proc.stderr is not None
    timed_lines: list[tuple[float, str]] = []
    for raw in proc.stdout:
        timed_lines.append((time.monotonic(), raw.rstrip("\r\n")))
    stderr_out = proc.stderr.read()
    rc = proc.wait(timeout=15.0)

    errs = []
    if rc != 1:
        errs.append(f"progress test expected exit 1, got {rc}\n{timed_lines}\n{stderr_out}")
    if not timed_lines:
        return errs + ["progress test produced no stdout"]

    lines = [line for _, line in timed_lines]
    fail_lines = [line for line in lines if line == "JIT: FAST_FAIL: failed (exit 1)"]
    if len(fail_lines) != 1:
        errs.append(f"expected FAST_FAIL line exactly once, got {len(fail_lines)}:\n{lines}")

    progress_entries = [(ts, line) for ts, line in timed_lines if PROGRESS_RE.match(line)]
    if not progress_entries:
        errs.append(f"expected progress line while slow case ran, got:\n{lines}")
    else:
        for _, line in progress_entries:
            m = PROGRESS_RE.match(line)
            assert m is not None
            done_n, total_n, failed_n = int(m.group(1)), int(m.group(2)), int(m.group(3))
            if total_n != 3 or not (0 <= done_n <= 3) or not (0 <= failed_n <= 1):
                errs.append(f"invalid progress counts in line: {line!r}")

    summary_ts, summary_line = timed_lines[-1]
    m_sum = SUMMARY_RE.match(summary_line)
    if not m_sum or (int(m_sum.group(1)), int(m_sum.group(2)), int(m_sum.group(3))) != (3, 2, 1):
        errs.append(f"wrong final summary line: {summary_line!r}")
    elif progress_entries:
        first_progress_ts = progress_entries[0][0]
        if summary_ts - first_progress_ts < 0.2:
            errs.append(
                f"progress line did not arrive before end "
                f"(delta={summary_ts - first_progress_ts:.3f} s):\n{lines}"
            )
    return errs


def main() -> int:
    tests = [
        ("all pass & special names", test_all_pass_and_special_names),
        ("255 listing cap & filters", test_listing_255_cap_and_filters),
        ("every failure reason & --out logs", test_every_failure_reason_and_out_logs),
        ("--min-cases", test_min_cases),
        ("--qemu empty direct exec", test_empty_qemu_direct_exec),
        ("exit code 2 conditions", test_exit_code_2_errors),
        ("grandchild pipe timeout", test_timeout_grandchild_pipe),
        ("progress & streaming failures", test_progress_and_streaming_failures),
    ]

    failures: list[str] = []
    for label, fn in tests:
        with tempfile.TemporaryDirectory(prefix="jit-selftest-") as tmp:
            for err in fn(Path(tmp)):
                failures.append(f"[{label}] {err}")

    for err in test_unit_helpers():
        failures.append(f"[unit helpers] {err}")

    total = len(tests) + 1
    failed_groups = len({f.split("]", 1)[0] for f in failures})
    for failure in failures:
        print("run-jit-tests-selftest:", failure)
    print(f"run-jit-tests-selftest: {total - failed_groups} of {total} groups passed")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
