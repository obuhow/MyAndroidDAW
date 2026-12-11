#!/usr/bin/env python3
import argparse, json, os, platform, re, subprocess, sys, xml.etree.ElementTree as ET
from pathlib import Path

def git(cmd):
    try:
        return subprocess.check_output(cmd, text=True).strip()
    except Exception:
        return None

def find_files(root, suffix):
    if not root or not os.path.isdir(root):
        return []
    out = []
    for dp, _, files in os.walk(root):
        for f in files:
            if f.endswith(suffix):
                out.append(os.path.join(dp, f))
    return out

def parse_junit(path):
    passed = 0
    failed = 0
    failures = []
    try:
        tree = ET.parse(path)
        for tc in tree.iter("testcase"):
            if tc.find("failure") is not None or tc.find("error") is not None:
                failed += 1
                failures.append(tc.get("name", ""))
            else:
                passed += 1
    except Exception:
        pass
    return passed, failed, failures

def read_text(path):
    try:
        return Path(path).read_text(errors="replace")
    except Exception:
        return ""

def parse_witness(dirpath):
    info = {
        "duration_seconds": None,
        "passed": False,
        "pcm_frame_counts": {},
        "numerical_results": {},
        "memory_rss_kib": None,
        "production_quota_bytes": None,
        "test_quota_bytes": None,
        "log": None,
    }
    if not dirpath or not os.path.isdir(dirpath):
        return info
    logs = []
    for dp, _, files in os.walk(dirpath):
        for f in files:
            if f.endswith(".log") or f.startswith("witness"):
                logs.append(os.path.join(dp, f))
    # also any text files
    if not logs:
        for dp, _, files in os.walk(dirpath):
            for f in files:
                logs.append(os.path.join(dp, f))
    text = ""
    for log in logs:
        text += read_text(log) + "\n"
    info["log"] = text[:1000]
    if "STORAGE_WITNESS=PASS" in text:
        info["passed"] = True
    m = re.search(r"recorded_wav_frames=(\d+)", text)
    if m:
        info["pcm_frame_counts"]["recorded_wav_frames"] = int(m.group(1))
    m = re.search(r"looped_source_frames=(\d+)", text)
    if m:
        info["pcm_frame_counts"]["looped_source_frames"] = int(m.group(1))
    m = re.search(r"PCM bitwise_equal_floats=(\d+)", text)
    if m:
        info["pcm_frame_counts"]["bitwise_equal_floats"] = int(m.group(1))
    m = re.search(r"dry_frames=(\d+)", text)
    if m:
        info["pcm_frame_counts"]["dry_frames"] = int(m.group(1))
    m = re.search(r"wet_frames=(\d+)", text)
    if m:
        info["pcm_frame_counts"]["wet_frames"] = int(m.group(1))
    m = re.search(r"incremental_build_frames=(\d+)/(\d+)", text)
    if m:
        info["numerical_results"]["modulation_frames"] = int(m.group(1))
        info["numerical_results"]["harmonic_frames"] = int(m.group(2)) if False else None
    m = re.search(r"maxRSS_KiB=(\d+)", text)
    if m:
        info["memory_rss_kib"] = int(m.group(1))
    m = re.search(r"production_quota_bytes=(\d+)", text)
    if m:
        info["production_quota_bytes"] = int(m.group(1))
    m = re.search(r"aggregate_quota_bytes=(\d+)", text)
    if m:
        info["test_quota_bytes"] = int(m.group(1))
    # duration from seconds= in dry line or frames
    m = re.search(r"seconds=([0-9.]+)", text)
    if m:
        try:
            info["duration_seconds"] = float(m.group(1))
        except ValueError:
            pass
    if info["duration_seconds"] is None:
        lf = info["pcm_frame_counts"].get("looped_source_frames")
        if lf:
            info["duration_seconds"] = lf / 48000.0
    return info

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", required=True)
    ap.add_argument("--profile", default="smoke")
    ap.add_argument("--candidate-sha", default=os.environ.get("CANDIDATE_SHA", ""))
    ap.add_argument("--tree-sha", default=os.environ.get("TREE_SHA", ""))
    ap.add_argument("--run-id", default=os.environ.get("GITHUB_RUN_ID", ""))
    ap.add_argument("--status", default="SUBMITTED_FOR_CI")
    ap.add_argument("--release-dir", default="")
    ap.add_argument("--asan-dir", default="")
    ap.add_argument("--tsan-dir", default="")
    ap.add_argument("--witness-dir", default="")
    args = ap.parse_args()

    passed_tests = 0
    failed_tests = []
    missing_evidence = []
    sanitizer_status = {}
    leak_status = "NOT_RUN"
    witness_info = None

    # Release / JUnit
    junit_files = find_files(args.release_dir, ".xml")
    if not junit_files and args.release_dir:
        # maybe manifest only
        pass
    if not junit_files:
        missing_evidence.append("release-junit")
    for jf in junit_files:
        p, f, fails = parse_junit(jf)
        passed_tests += p
        failed_tests.extend(fails)
        if f > 0:
            pass
    # manifest presence
    manifest_files = find_files(args.release_dir, "ctest-manifest.json")
    if args.release_dir and not manifest_files and not junit_files:
        missing_evidence.append("release-manifest")

    # ASan
    asan_present = bool(args.asan_dir and os.path.isdir(args.asan_dir) and os.listdir(args.asan_dir))
    if asan_present:
        text = ""
        for dp, _, files in os.walk(args.asan_dir):
            for f in files:
                text += read_text(os.path.join(dp, f)) + "\n"
        if "LeakSanitizer" in text or "ERROR: Leak" in text:
            leak_status = "LEAKS_DETECTED"
        else:
            leak_status = "PASS"
        sanitizer_status["asan"] = "PASS" if "FAIL" not in text.upper() else "FAIL"
    else:
        sanitizer_status["asan"] = "MISSING"
        missing_evidence.append("asan-logs")

    # TSan
    tsan_present = bool(args.tsan_dir and os.path.isdir(args.tsan_dir) and os.listdir(args.tsan_dir))
    if tsan_present:
        text = ""
        for dp, _, files in os.walk(args.tsan_dir):
            for f in files:
                text += read_text(os.path.join(dp, f)) + "\n"
        sanitizer_status["tsan"] = "PASS" if "FAIL" not in text.upper() and "WARNING: ThreadSanitizer" not in text else "FAIL"
    else:
        sanitizer_status["tsan"] = "MISSING"
        missing_evidence.append("tsan-logs")

    # Witness
    if args.witness_dir and os.path.isdir(args.witness_dir):
        # find subdirs that look like witness outputs
        candidates = []
        for name in os.listdir(args.witness_dir):
            p = os.path.join(args.witness_dir, name)
            if os.path.isdir(p):
                candidates.append(p)
        if not candidates:
            candidates = [args.witness_dir]
        # parse all and aggregate; store first as primary
        witness_infos = [parse_witness(c) for c in candidates]
        witness_info = witness_infos[0] if witness_infos else None
        # if multiple, record list
        if not any(w["passed"] for w in witness_infos) and args.profile in ("storage-5min", "storage-30min", "full"):
            missing_evidence.append("witness-pass")
        if not any(os.listdir(c) for c in candidates if os.path.isdir(c)):
            missing_evidence.append("witness-metrics")
    else:
        if args.profile in ("storage-5min", "storage-30min", "full"):
            missing_evidence.append("witness-metrics")
        witness_info = parse_witness(None)

    report = {
        "schema_version": 1,
        "task_id": "CI-01",
        "candidate_commit_sha": args.candidate_sha or git(["git", "rev-parse", "HEAD"]),
        "source_tree_sha": args.tree_sha or git(["git", "rev-parse", "HEAD^{tree}"]),
        "workflow_run_id": args.run_id,
        "runner_environment": platform.platform(),
        "verification_profile": args.profile,
        "test_counts": {"passed": passed_tests, "failed": len(failed_tests)},
        "failed_tests": failed_tests,
        "skipped_tests": [],
        "test_manifest_comparison": None,
        "sanitizer_configuration": sanitizer_status,
        "sanitizer_execution_status": "PASS" if all(v != "MISSING" for v in sanitizer_status.values()) else "MISSING",
        "leak_detection_status": leak_status,
        "witness_duration": (witness_info["duration_seconds"] if witness_info else None),
        "pcm_frame_counts": (witness_info["pcm_frame_counts"] if witness_info else {}),
        "analysis_frame_counts": {},
        "numerical_comparison_results": (witness_info["numerical_results"] if witness_info else {}),
        "memory_budget_measurements": {
            "max_rss_kib": (witness_info["memory_rss_kib"] if witness_info else None),
            "unverified_categories": ["heap", "stack", "cache_working_set"],
        },
        "disk_quota_measurements": {
            "production_quota_bytes": (witness_info["production_quota_bytes"] if witness_info else None),
            "test_only_quota_bytes": (witness_info["test_quota_bytes"] if witness_info else None),
        },
        "artifact_references": [],
        "mandatory_gate_status": args.status,
        "missing_evidence": missing_evidence,
        "final_automated_verdict": args.status,
    }

    if missing_evidence or failed_tests:
        report["mandatory_gate_status"] = "FAIL"
        report["final_automated_verdict"] = "FAIL"

    os.makedirs(os.path.dirname(args.out) or ".", exist_ok=True)
    with open(args.out, "w") as f:
        json.dump(report, f, indent=2)
    print(f"Wrote {args.out}")

if __name__ == "__main__":
    main()
