#!/usr/bin/env python3
"""Run XenDroid Plus's ARM64 Catch2 JIT test suite, one process per test case.

The test executable is a static arm64 binary built with Catch2 v2.13.10 and
emulated on an x86_64 Linux host via qemu-aarch64-static. Running each test
case in its own process prevents a faulting JIT case from taking down the rest
of the suite, and strict validation of both listing and per-case results makes
sure a silent "no tests ran" or early exit(0) is never reported as a pass.

Catch2 v2.13.10 specifics (see third_party/catch/single_include/catch2/catch.hpp):
  * --list-test-names-only prints one name per line (quoting names that start
    with '#') and exits with min(255, listed_count).
  * A quoted name filter ("...") keeps '[', ']', '~', spaces, and leading '-'
    literal, but ',', '"', and '\\' still must be backslash-escaped, and a
    leading lowercase "exclude:" is turned into an exclusion even when quoted
    (avoided by capitalising the initial 'E', as NamePattern is case-insensitive).
  * Without -w NoTests, a filter matching zero cases exits 0. Even with
    -w NoTests (which exits 2 on no match), an invalid filter still exits 0,
    and a test with 2 failed assertions also exits 2. Exit status alone is
    therefore not enough: a passing case must exit 0 AND print a Catch2 totals
    summary showing at least one test case ran.

Exit codes:
  0  all listed cases passed (and at least --min-cases were listed)
  1  one or more cases failed/crashed/timed out/did not run, or too few cases
  2  suite could not run (bad arguments, missing exe/qemu, broken listing)
"""

from __future__ import annotations

import argparse
from concurrent.futures import FIRST_COMPLETED, ThreadPoolExecutor, wait
from dataclasses import dataclass
import hashlib
import math
import os
from pathlib import Path
import re
import shlex
import shutil
import signal
import subprocess
import sys
import time

DEFAULT_QEMU = "qemu-aarch64-static -cpu max"
DEFAULT_TIMEOUT = 600.0
DEFAULT_MIN_CASES = 1
CATCH_MAX_EXIT_CODE = 255
PROGRESS_INTERVAL = 15.0
POST_KILL_DRAIN_TIMEOUT = 1.0

# Standard Linux/POSIX signal numbers (consistent across x86_64 and arm64 for 1..31),
# kept as a table so signal names resolve identically on Windows and Linux.
POSIX_SIGNALS: dict[int, str] = {
    1: "SIGHUP",
    2: "SIGINT",
    3: "SIGQUIT",
    4: "SIGILL",
    5: "SIGTRAP",
    6: "SIGABRT",
    7: "SIGBUS",
    8: "SIGFPE",
    9: "SIGKILL",
    10: "SIGUSR1",
    11: "SIGSEGV",
    12: "SIGUSR2",
    13: "SIGPIPE",
    14: "SIGALRM",
    15: "SIGTERM",
    16: "SIGSTKFLT",
    17: "SIGCHLD",
    18: "SIGCONT",
    19: "SIGSTOP",
    20: "SIGTSTP",
    24: "SIGXCPU",
    25: "SIGXFSZ",
    31: "SIGSYS",
}

WINDOWS_CRASH_CODES: dict[int, str] = {
    0xC0000005: "SIGSEGV",  # STATUS_ACCESS_VIOLATION
    0xC00000FD: "SIGSEGV",  # STATUS_STACK_OVERFLOW
    0xC000001D: "SIGILL",   # STATUS_ILLEGAL_INSTRUCTION
    0xC0000094: "SIGFPE",   # STATUS_INTEGER_DIVIDE_BY_ZERO
    0xC000008E: "SIGFPE",   # STATUS_FLOAT_DIVIDE_BY_ZERO
    0xC0000409: "SIGABRT",  # STATUS_STACK_BUFFER_OVERRUN / fastfail
}

WINDOWS_RESERVED_NAMES = {
    "CON", "PRN", "AUX", "NUL",
    *(f"COM{i}" for i in range(1, 10)),
    *(f"LPT{i}" for i in range(1, 10)),
}

ANSI_RE = re.compile(r"\x1b\[[0-9;]*[A-Za-z]")
QEMU_SIGNAL_RE = re.compile(r"qemu:\s*uncaught target signal\s+(\d+)(?:\s*\([^)]*\))?", re.I)
CATCH_ALL_PASSED_RE = re.compile(
    r"^All tests passed \(\d+ assertions? in (\d+) test cases?\)$", re.M
)
CATCH_TEST_CASES_RE = re.compile(r"^test cases:\s*(\d+)\s*\|(.*)$", re.M)
CATCH_UNEXPECTED_FAIL_RE = re.compile(r"\b[1-9]\d*\s+failed(?!\s+as\s+expected)\b")
CATCH_NO_TESTS_RE = re.compile(
    r"^(?:No tests ran|No test cases matched |Invalid Filter: )", re.M
)
CATCH_FATAL_SIGNAL_RE = re.compile(
    r"due to a fatal error condition:\s*\n\s*(SIG[A-Z0-9]+)\b", re.M
)


class SuiteError(Exception):
    """Unrecoverable setup or listing error (maps to exit status 2)."""


@dataclass
class CaseResult:
    name: str
    status: str  # "passed", "failed", "crashed", "timeout", "did_not_run"
    reason: str
    cmd: list[str]
    returncode: int | None
    stdout: str
    stderr: str


def decode_output(data: bytes | str | None) -> str:
    if data is None:
        return ""
    if isinstance(data, bytes):
        return data.decode("utf-8", errors="replace")
    return data


def strip_ansi(text: str) -> str:
    return ANSI_RE.sub("", text)


def signal_name(sig: int) -> str:
    if sig in POSIX_SIGNALS:
        return POSIX_SIGNALS[sig]
    try:
        return signal.Signals(sig).name
    except (ValueError, AttributeError):
        return f"signal {sig}"


def parse_listed_name(line: str) -> str:
    """Undo Catch2 listTestsNamesOnly()'s quoting of names starting with '#'."""
    if line.startswith('"#') and line.endswith('"') and len(line) >= 2:
        return line[1:-1]
    return line


def name_to_filter(name: str) -> str:
    """Convert an exact Catch2 v2.13.10 test case name into a CLI filter argument."""
    # Catch2's TestSpecParser::preprocessPattern() checks case-sensitive
    # startsWith(token, "exclude:") even inside QuotedName mode, whereas
    # NamePattern matches case-insensitively.
    if name.startswith("exclude:"):
        name = "E" + name[1:]
    escaped = name.replace("\\", "\\\\").replace('"', '\\"').replace(",", "\\,")
    return f'"{escaped}"'


def resolve_qemu_prefix(raw: str) -> list[str]:
    try:
        tokens = shlex.split(raw)
    except ValueError as exc:
        raise SuiteError(f"invalid --qemu value: {exc}") from exc
    if not tokens:
        return []
    qemu_bin = tokens[0]
    has_sep = os.sep in qemu_bin or (os.altsep is not None and os.altsep in qemu_bin)
    if has_sep:
        path = Path(qemu_bin)
        if not path.is_file():
            raise SuiteError(f"qemu binary not found: {qemu_bin}")
        if os.name != "nt" and not os.access(path, os.X_OK):
            raise SuiteError(f"qemu binary is not executable: {qemu_bin}")
    elif shutil.which(qemu_bin) is None:
        raise SuiteError(f"qemu binary not found in PATH: {qemu_bin}")
    return tokens


def validate_exe(raw: str, qemu_prefix: list[str]) -> Path:
    exe = Path(raw)
    if not exe.is_file():
        raise SuiteError(f"test executable not found: {raw}")
    if not qemu_prefix and os.name != "nt" and not os.access(exe, os.X_OK):
        raise SuiteError(f"test executable is not executable: {raw}")
    return exe


def prepare_out_dir(raw: str | None) -> Path | None:
    if raw is None:
        return None
    out_dir = Path(raw)
    if out_dir.exists() and not out_dir.is_dir():
        raise SuiteError(f"--out path exists and is not a directory: {raw}")
    try:
        out_dir.mkdir(parents=True, exist_ok=True)
    except OSError as exc:
        raise SuiteError(f"cannot create --out directory '{raw}': {exc}") from exc
    return out_dir


def first_error_snippet(stderr: str, stdout: str) -> str:
    for stream in (stderr, stdout):
        for line in stream.splitlines():
            stripped = line.strip()
            if stripped:
                return stripped[:200]
    return ""


def disable_core_dumps() -> None:
    """Disable core dumps for this process and child processes on POSIX."""
    if os.name == "nt":
        return
    try:
        import resource
    except ImportError:
        return
    try:
        resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    except (OSError, ValueError):
        pass


def _kill_process(proc: subprocess.Popen[bytes]) -> None:
    """Kill the process group on POSIX or the process on Windows."""
    if os.name != "nt":
        try:
            os.killpg(proc.pid, signal.SIGKILL)
            return
        except ProcessLookupError:
            return
        except OSError:
            pass
    try:
        proc.kill()
    except OSError:
        pass


def run_process(
    cmd: list[str],
    timeout: float,
) -> tuple[int | None, str, str, bool]:
    """Run cmd with timeout, killing the POSIX process group on expiry."""
    popen_kwargs: dict[str, object] = {
        "stdout": subprocess.PIPE,
        "stderr": subprocess.PIPE,
    }
    if os.name != "nt":
        popen_kwargs["start_new_session"] = True
    proc = subprocess.Popen(cmd, **popen_kwargs)  # type: ignore[arg-type]
    try:
        raw_out, raw_err = proc.communicate(timeout=timeout)
        return proc.returncode, decode_output(raw_out), decode_output(raw_err), False
    except subprocess.TimeoutExpired as exc:
        _kill_process(proc)
        try:
            drain_out, drain_err = proc.communicate(timeout=POST_KILL_DRAIN_TIMEOUT)
        except subprocess.TimeoutExpired as drain_exc:
            drain_out = drain_exc.stdout if drain_exc.stdout is not None else exc.stdout
            drain_err = drain_exc.stderr if drain_exc.stderr is not None else exc.stderr
            for stream in (proc.stdout, proc.stderr):
                if stream is not None:
                    try:
                        stream.close()
                    except (OSError, ValueError):
                        pass
            try:
                proc.wait(timeout=POST_KILL_DRAIN_TIMEOUT)
            except subprocess.TimeoutExpired:
                pass
        return None, decode_output(drain_out), decode_output(drain_err), True
    except BaseException:
        _kill_process(proc)
        try:
            proc.wait(timeout=POST_KILL_DRAIN_TIMEOUT)
        except subprocess.TimeoutExpired:
            pass
        raise


def list_cases(
    qemu_prefix: list[str],
    exe: Path,
    filters: list[str],
    timeout: float,
) -> list[str]:
    """Ask Catch2 for the matching test case names and validate its exit code."""
    cmd = [*qemu_prefix, str(exe), "--list-test-names-only", *filters]
    try:
        rc, stdout, stderr, timed_out = run_process(cmd, timeout)
    except OSError as exc:
        raise SuiteError(f"failed to execute test binary for listing: {exc}") from exc

    if timed_out or rc is None:
        raise SuiteError(
            f"listing test cases timed out after {timeout:g} s"
        )

    clean_err = strip_ansi(stderr)

    if rc < 0:
        raise SuiteError(
            f"listing test cases crashed ({signal_name(-rc)})"
        )
    qemu_sig = QEMU_SIGNAL_RE.search(clean_err)
    if qemu_sig and rc != 0:
        raise SuiteError(
            f"listing test cases crashed ({signal_name(int(qemu_sig.group(1)))})"
        )
    if "Error(s) in input:" in clean_err or "Errors occurred during startup!" in clean_err:
        snippet = first_error_snippet(clean_err, stdout)
        raise SuiteError(f"listing test cases failed: {snippet}")

    raw_lines = stdout.splitlines()
    if any(not line for line in raw_lines):
        raise SuiteError("listing test cases returned malformed blank line(s)")

    cases = [parse_listed_name(line) for line in raw_lines]
    expected_rc = min(CATCH_MAX_EXIT_CODE, len(cases))
    if rc != expected_rc:
        snippet = first_error_snippet(clean_err, stdout)
        detail = f": {snippet}" if snippet else ""
        raise SuiteError(
            f"listing test cases failed (exit {rc}, expected {expected_rc} for "
            f"{len(cases)} listed case(s)){detail}"
        )

    if len(set(cases)) != len(cases):
        raise SuiteError("listing test cases returned duplicate case names")

    return cases


def classify_result(
    returncode: int,
    stdout: str,
    stderr: str,
) -> tuple[str, str]:
    """Classify a completed single-case Catch2 process into (status, reason)."""
    clean_out = strip_ansi(stdout).replace("\r\n", "\n")
    clean_err = strip_ansi(stderr).replace("\r\n", "\n")

    # 1. Direct OS signal termination (POSIX negative returncode).
    if returncode < 0:
        return "crashed", f"crashed ({signal_name(-returncode)})"

    # 2. Signal crash reported by QEMU user-mode even if exit code was translated.
    qemu_sig = QEMU_SIGNAL_RE.search(clean_err)
    if qemu_sig and returncode != 0:
        return "crashed", f"crashed ({signal_name(int(qemu_sig.group(1)))})"

    all_passed_matches = list(CATCH_ALL_PASSED_RE.finditer(clean_out))
    test_cases_matches = list(CATCH_TEST_CASES_RE.finditer(clean_out))
    has_summary = bool(all_passed_matches or test_cases_matches)
    no_tests_ran = bool(CATCH_NO_TESTS_RE.search(clean_out))

    # 3. Exit code 0: require a Catch2 summary proving at least one case ran.
    if returncode == 0:
        if no_tests_ran and not has_summary:
            return "did_not_run", "did not run (no tests ran)"
        if all_passed_matches:
            ran = int(all_passed_matches[-1].group(1))
            if ran >= 1:
                return "passed", "passed"
            return "did_not_run", "did not run (0 test cases ran)"
        if test_cases_matches:
            ran = int(test_cases_matches[-1].group(1))
            rest = test_cases_matches[-1].group(2)
            if CATCH_UNEXPECTED_FAIL_RE.search(rest):
                return "failed", "failed (reported failure despite exit 0)"
            if ran >= 1:
                return "passed", "passed"
            return "did_not_run", "did not run (0 test cases ran)"
        return "did_not_run", "did not run (exit 0 without Catch2 summary)"

    # 4. Non-zero exit code: separate did-not-run, crash, and assertion failure.
    if no_tests_ran and not has_summary:
        return "did_not_run", f"did not run (no matching test, exit {returncode})"

    if not has_summary and (
        "Errors occurred during startup!" in clean_err
        or "Error(s) in input:" in clean_err
    ):
        return "did_not_run", f"did not run (Catch2 error, exit {returncode})"

    if not has_summary:
        fatal_sig = CATCH_FATAL_SIGNAL_RE.search(clean_out + "\n" + clean_err)
        if fatal_sig:
            return "crashed", f"crashed ({fatal_sig.group(1)})"
        if 128 < returncode <= 128 + 64:
            return "crashed", f"crashed ({signal_name(returncode - 128)})"
        if returncode in WINDOWS_CRASH_CODES:
            return "crashed", f"crashed ({WINDOWS_CRASH_CODES[returncode]})"

    return "failed", f"failed (exit {returncode})"


def run_case(
    qemu_prefix: list[str],
    exe: Path,
    name: str,
    timeout: float,
) -> CaseResult:
    cmd = [*qemu_prefix, str(exe), "-w", "NoTests", name_to_filter(name)]
    try:
        rc, stdout, stderr, timed_out = run_process(cmd, timeout)
    except OSError as exc:
        return CaseResult(
            name=name,
            status="did_not_run",
            reason=f"did not run (exec error: {exc})",
            cmd=cmd,
            returncode=None,
            stdout="",
            stderr=str(exc),
        )

    if timed_out or rc is None:
        return CaseResult(
            name=name,
            status="timeout",
            reason=f"timeout ({timeout:g} s)",
            cmd=cmd,
            returncode=None,
            stdout=stdout,
            stderr=stderr,
        )

    status, reason = classify_result(rc, stdout, stderr)
    return CaseResult(
        name=name,
        status=status,
        reason=reason,
        cmd=cmd,
        returncode=rc,
        stdout=stdout,
        stderr=stderr,
    )


def allocate_log_filename(name: str, used_lower: set[str]) -> str:
    safe = re.sub(r"[^A-Za-z0-9._-]+", "_", name).strip("._")
    if not safe:
        safe = "case"
    if safe.upper().split(".", 1)[0] in WINDOWS_RESERVED_NAMES:
        safe = f"_{safe}"
    if len(safe) > 120:
        safe = safe[:120].rstrip("._") or "case"

    candidate = f"{safe}.log"
    if candidate.lower() in used_lower:
        digest = hashlib.sha256(name.encode("utf-8")).hexdigest()[:8]
        candidate = f"{safe}_{digest}.log"
        counter = 2
        while candidate.lower() in used_lower:
            candidate = f"{safe}_{digest}_{counter}.log"
            counter += 1
    used_lower.add(candidate.lower())
    return candidate


def write_failure_logs(out_dir: Path, failures: list[CaseResult]) -> None:
    used_lower: set[str] = set()
    for result in failures:
        filename = allocate_log_filename(result.name, used_lower)
        rc_label = "timeout" if result.returncode is None else str(result.returncode)
        parts = [
            f"case: {result.name}\n",
            f"status: {result.reason}\n",
            f"command: {shlex.join(result.cmd)}\n",
            f"returncode: {rc_label}\n",
            "\n--- stdout ---\n",
            result.stdout,
        ]
        if result.stdout and not result.stdout.endswith("\n"):
            parts.append("\n")
        parts.append("--- stderr ---\n")
        parts.append(result.stderr)
        if result.stderr and not result.stderr.endswith("\n"):
            parts.append("\n")
        try:
            (out_dir / filename).write_text("".join(parts), encoding="utf-8")
        except OSError as exc:
            raise SuiteError(
                f"failed to write log for '{result.name}' in '{out_dir}': {exc}"
            ) from exc


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Run Catch2 ARM64 JIT test cases in isolated per-case processes."
    )
    parser.add_argument("--exe", required=True, help="Path to the Catch2 test executable")
    parser.add_argument(
        "--qemu",
        default=DEFAULT_QEMU,
        help=f'Command prefix split with shlex (default: "{DEFAULT_QEMU}"); empty runs directly',
    )
    parser.add_argument(
        "--jobs",
        type=int,
        default=os.cpu_count() or 1,
        help="Parallel worker processes (default: CPU count)",
    )
    parser.add_argument(
        "--timeout",
        type=float,
        default=DEFAULT_TIMEOUT,
        help=f"Per-case timeout in seconds (default: {int(DEFAULT_TIMEOUT)})",
    )
    parser.add_argument(
        "--out",
        default=None,
        help="Directory where full output of each non-passing case is written",
    )
    parser.add_argument(
        "--min-cases",
        type=int,
        default=DEFAULT_MIN_CASES,
        help=f"Fail if fewer than N cases are listed (default: {DEFAULT_MIN_CASES})",
    )
    parser.add_argument(
        "filters",
        nargs="*",
        metavar="filtro",
        help="Catch2 filter(s) forwarded when listing test cases",
    )
    args = parser.parse_args(argv)
    if args.jobs < 1:
        raise SuiteError(f"--jobs must be >= 1, got {args.jobs}")
    if not math.isfinite(args.timeout) or args.timeout <= 0:
        raise SuiteError(f"--timeout must be > 0, got {args.timeout}")
    if args.min_cases < 0:
        raise SuiteError(f"--min-cases must be >= 0, got {args.min_cases}")
    return args


def run_suite(argv: list[str] | None = None) -> int:
    started = time.monotonic()
    disable_core_dumps()
    args = parse_args(argv)
    qemu_prefix = resolve_qemu_prefix(args.qemu)
    exe = validate_exe(args.exe, qemu_prefix)
    out_dir = prepare_out_dir(args.out)

    cases = list_cases(qemu_prefix, exe, args.filters, args.timeout)
    if len(cases) < args.min_cases:
        print(
            f"JIT: listed {len(cases)} case(s), fewer than --min-cases {args.min_cases}",
            flush=True,
        )
        return 1

    results: list[CaseResult] = []
    indexed_failures: list[tuple[int, CaseResult]] = []
    if cases:
        workers = min(args.jobs, len(cases))
        total = len(cases)
        done_count = 0
        failed_count = 0
        interval = PROGRESS_INTERVAL
        next_progress = time.monotonic() + interval
        with ThreadPoolExecutor(max_workers=workers) as pool:
            fut_to_index = {
                pool.submit(run_case, qemu_prefix, exe, name, args.timeout): idx
                for idx, name in enumerate(cases)
            }
            pending = set(fut_to_index)
            while pending:
                wait_timeout = max(0.0, next_progress - time.monotonic())
                done_futs, pending = wait(
                    pending,
                    timeout=wait_timeout,
                    return_when=FIRST_COMPLETED,
                )
                for fut in done_futs:
                    result = fut.result()
                    results.append(result)
                    done_count += 1
                    if result.status != "passed":
                        failed_count += 1
                        indexed_failures.append((fut_to_index[fut], result))
                        print(f"JIT: {result.name}: {result.reason}", flush=True)
                now = time.monotonic()
                if pending and now >= next_progress:
                    print(
                        f"JIT: {done_count}/{total} cases done, {failed_count} failed",
                        flush=True,
                    )
                    next_progress = now + interval

    failures = [r for _, r in sorted(indexed_failures, key=lambda pair: pair[0])]
    if out_dir is not None and failures:
        write_failure_logs(out_dir, failures)

    passed = len(results) - len(failures)
    elapsed = int(round(time.monotonic() - started))
    print(
        f"JIT: {len(results)} cases, {passed} passed, {len(failures)} failed in {elapsed} s",
        flush=True,
    )
    return 1 if failures else 0


def main(argv: list[str] | None = None) -> int:
    try:
        return run_suite(argv)
    except SuiteError as exc:
        print(f"run-jit-tests: {exc}", file=sys.stderr)
        return 2
    except KeyboardInterrupt:
        print("run-jit-tests: interrupted", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
