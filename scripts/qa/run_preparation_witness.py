"""Run the full preparation witness with an independent Linux process deadline."""

import argparse
import itertools
import os
from pathlib import Path
import signal
import subprocess
import time


WITNESS_SECONDS = 240
DIAGNOSTIC_SECONDS = 15


def capture_threads(pid, diagnostics, deadline):
    # Bound sampling even if a broken witness creates many threads.
    tasks = Path(f"/proc/{pid}/task")
    try:
        for task in itertools.islice(tasks.iterdir(), 32):
            if time.monotonic() >= deadline:
                break
            try:
                fields = (task / "stat").read_text().rsplit(") ", 1)[1].split()
                wchan = (task / "wchan").read_text().strip()
                print(
                    f"tid={task.name} state={fields[0]} user_ticks={fields[11]} "
                    f"system_ticks={fields[12]} wchan={wchan}",
                    file=diagnostics,
                )
            except OSError as error:
                print(f"tid={task.name} unavailable: {error}", file=diagnostics)
    except OSError as error:
        print(f"thread state unavailable: {error}", file=diagnostics)


def signal_group(pid, sig):
    try:
        os.killpg(pid, sig)
    except ProcessLookupError:
        pass


def terminate(process, diagnostics):
    deadline = time.monotonic() + DIAGNOSTIC_SECONDS
    print(f"preparation_watchdog=TIMEOUT witness_deadline_seconds={WITNESS_SECONDS}",
          file=diagnostics, flush=True)
    try:
        capture_threads(process.pid, diagnostics, deadline - 5)
    finally:
        signal_group(process.pid, signal.SIGTERM)
        try:
            process.wait(timeout=max(0, min(2, deadline - time.monotonic())))
        except subprocess.TimeoutExpired:
            pass
        # The witness may have forked a negative control. Reap the leader and
        # kill any remaining members even when the leader accepted SIGTERM.
        signal_group(process.pid, signal.SIGKILL)
        try:
            status = process.wait(timeout=max(0, deadline - time.monotonic()))
            print(f"witness_exit={status}", file=diagnostics)
        except subprocess.TimeoutExpired:
            print("witness did not exit after SIGKILL", file=diagnostics)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("log", type=Path)
    args = parser.parse_args()
    args.log.parent.mkdir(parents=True, exist_ok=True)
    diagnostics_path = args.log.with_name(f"{args.log.stem}-watchdog.log")
    with args.log.open("w") as log, diagnostics_path.open("w") as diagnostics:
        started = time.monotonic()
        process = subprocess.Popen(
            [args.binary.resolve(), args.output],
            stdout=log, stderr=subprocess.STDOUT, start_new_session=True,
        )
        try:
            status = process.wait(timeout=max(0, WITNESS_SECONDS - (time.monotonic() - started)))
        except subprocess.TimeoutExpired:
            terminate(process, diagnostics)
            status = 124
        print(f"preparation_watchdog exit={status} elapsed_ms={int((time.monotonic() - started) * 1000)}",
              file=diagnostics)
    # A timeout can race with the final print. The verdict belongs to the
    # supervisor if the process missed the deadline.
    if status == 124:
        last_completed = "none"
        with args.log.open("r+", errors="replace") as log:
            lines = log.readlines()
            for line in lines:
                if line.startswith("preparation_phase END phase="):
                    last_completed = line.split()[2].removeprefix("phase=")
            log.seek(0)
            log.writelines(
                line for line in lines if not line.startswith("preparation_memory_witness=PASS")
            )
            log.truncate()
        with diagnostics_path.open("a") as diagnostics:
            print(f"preparation_phase TIMEOUT last_completed={last_completed}", file=diagnostics)
    phase_times = []
    for path in (args.log, diagnostics_path):
        with path.open(errors="replace") as log:
            for line in log:
                print(line, end="")
                if line.startswith("preparation_phase END phase="):
                    _, _, phase, elapsed, *_ = line.split()
                    phase_times.append(f"{phase.removeprefix('phase=')}:{elapsed.removeprefix('elapsed_ms=')}")
                elif line.startswith("preparation_runtime elapsed_ms="):
                    phase_times.append(f"total:{line.split('=', 1)[1].strip()}")
    if os.environ.get("GITHUB_ACTIONS") == "true" and phase_times:
        print("::notice title=Preparation witness phase durations (ms)::" + " ".join(phase_times))
    return 128 - status if status < 0 else status


if __name__ == "__main__":
    raise SystemExit(main())
