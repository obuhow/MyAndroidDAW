#!/usr/bin/env python3
"""Build SHA-bound metrics from a successfully completed witness log."""

import argparse
import hashlib
import json
import re
import subprocess
from pathlib import Path

MIB = 1024 ** 2
GIB = 1024 ** 3
MEMORY_LIMITS = {"worker": 128 * MIB, "pcm": 64 * MIB,
                 "timeline": 32 * MIB, "aggregate": 224 * MIB}
# Preparation evidence schema 2 adds the independently tracked metadata
# component of the aggregate reservation. Schema 1 remains readable for
# evidence produced before that component was reported.
PREPARATION_METADATA_SCHEMA = 2
LATEST_SCHEMA = {"storage": 1, "preparation": PREPARATION_METADATA_SCHEMA}


def fields(text, *names):
    values = {}
    for name in names:
        matches = re.findall(rf"(?<!\S){re.escape(name)}=([^\s]*)", text)
        if len(matches) != 1:
            reason = "duplicate" if matches else "missing"
            raise ValueError(f"{reason} measurement: {name}")
        if not re.fullmatch(r"-?\d+", matches[0]):
            raise ValueError(f"invalid integer measurement: {name}")
        value = int(matches[0])
        if value < 0:
            raise ValueError(f"negative measurement: {name}")
        values[name] = value
    return values


def record(text, prefix):
    matches = [
        line for line in text.splitlines()
        if line.startswith(prefix) and
        (prefix.endswith("=") or len(line) == len(prefix) or
         line[len(prefix)] in " ;\t")
    ]
    if len(matches) != 1:
        raise ValueError(f"expected one {prefix.rstrip()} record")
    return matches[0]


def storage_metrics(text, seconds):
    status = [line for line in text.splitlines() if line.startswith("STORAGE_WITNESS=")]
    if (len(status) != 1 or
            not re.fullmatch(r"STORAGE_WITNESS=PASS(?:;.*)?", status[0])):
        raise ValueError("storage witness did not complete")

    quota = fields(record(text, "production_quota_bytes="),
                   "production_quota_bytes", "requested_bytes", "admission")
    frames = fields(record(text, "recorded_wav_frames="),
                    "recorded_wav_frames", "looped_source_frames")
    reservation = fields(record(text, "aggregate_quota_bytes="),
                         "aggregate_quota_bytes", "dry_reserved_bytes",
                         "wet_requested_bytes", "wet_admitted")
    capacity = fields(record(text, "measured_pcm_payload_capacity_bytes="),
                      "measured_pcm_payload_capacity_bytes", "analysis_page_capacity_bytes",
                      "control_capacity_bytes", "peak_reserved_disk_bytes", "maxRSS_KiB")
    pitch = fields(record(text, "valid_pitch_frames="), "valid_pitch_frames")
    build_line = record(text, "incremental_build_frames=")
    build = re.findall(r"(?<!\S)incremental_build_frames=([^\s]*)", build_line)
    if len(build) != 1 or not re.fullmatch(r"\d+/\d+", build[0]):
        raise ValueError("invalid incremental_build_frames")
    modulation, harmonic = (int(value) for value in build[0].split("/"))
    data = {**quota, **frames, **reservation, **capacity, **pitch,
            "modulation_frames": modulation, "harmonic_frames": harmonic}
    expected_quota = {300: GIB, 1800: 32 * GIB}.get(seconds)
    if (data["looped_source_frames"] != seconds * 48000 or
            data["production_quota_bytes"] != GIB or
            data["admission"] != int(0 < data["requested_bytes"] <= GIB) or
            (expected_quota is not None and data["aggregate_quota_bytes"] != expected_quota) or
            data["aggregate_quota_bytes"] < GIB or
            data["wet_admitted"] != 1 or
            data["dry_reserved_bytes"] != data["requested_bytes"] or
            data["peak_reserved_disk_bytes"] != data["dry_reserved_bytes"] + data["wet_requested_bytes"] or
            not 0 < data["peak_reserved_disk_bytes"] <= data["aggregate_quota_bytes"] or
            any(data[key] <= 0 for key in ("requested_bytes", "recorded_wav_frames",
                                           "modulation_frames", "harmonic_frames", "maxRSS_KiB",
                                           "wet_requested_bytes", "valid_pitch_frames",
                                           "measured_pcm_payload_capacity_bytes",
                                           "analysis_page_capacity_bytes", "control_capacity_bytes"))):
        raise ValueError("invalid storage witness metrics")
    return data


def preparation_metrics(text, schema_version=PREPARATION_METADATA_SCHEMA):
    if type(schema_version) is not int or schema_version not in (1, PREPARATION_METADATA_SCHEMA):
        raise ValueError("unsupported preparation evidence schema")
    status = record(text, "preparation_memory_witness=PASS")
    preparation_line = record(text, "preparation_metrics")
    data = fields(preparation_line, "sample_rate", "frames", "streams", "generations",
                  "worker_non_pool_peak_bytes", "pcm_resident_peak_bytes",
                  "timeline_resident_peak_bytes", "aggregate_owned_peak_bytes",
                  "reserved_bytes", "reserved_worker_bytes", "reserved_pcm_bytes",
                  "reserved_timeline_bytes", "retained_after_bytes")
    data.update(fields(status, "maxrss_kib"))
    for key, category in (("worker_non_pool_peak_bytes", "worker"),
                          ("pcm_resident_peak_bytes", "pcm"),
                          ("timeline_resident_peak_bytes", "timeline"),
                          ("aggregate_owned_peak_bytes", "aggregate"),
                          ("reserved_bytes", "aggregate"),
                          ("reserved_worker_bytes", "worker"),
                          ("reserved_pcm_bytes", "pcm"),
                          ("reserved_timeline_bytes", "timeline")):
        if not 0 < data[key] <= MEMORY_LIMITS[category]:
            raise ValueError(f"invalid preparation measurement: {key}")
    if (data["retained_after_bytes"] != 0 or data["maxrss_kib"] <= 0 or
            data["reserved_bytes"] != sum(data[f"reserved_{key}_bytes"]
                                          for key in ("worker", "pcm", "timeline")) or
            (data["sample_rate"], data["frames"], data["streams"], data["generations"]) !=
            (48000, 96000, 15, 2)):
        raise ValueError("invalid preparation lifetime or RSS measurement")
    production_line = record(text, "production_metrics")
    categories = ("worker", "pcm", "timeline", "aggregate")
    owned_keys = [f"{category}_owned_peak_bytes" for category in categories]
    reserve_keys = [f"{category}_reserved_bytes" for category in categories[:-1]]
    balance_keys = list(reserve_keys)
    if schema_version >= PREPARATION_METADATA_SCHEMA:
        balance_keys.append("metadata_reserved_bytes")
    production = fields(production_line, "sample_rate", "frames", "streams", *owned_keys,
                        *balance_keys, "aggregate_reserved_bytes", "disk_peak_bytes",
                        "export_pinned_disk_bytes", "export_metadata_owned_bytes",
                        "snapshot_inline_bytes", "capture_owned_peak_bytes",
                        "borrowed_source_owned_bytes", "retained_after_bytes", "maxrss_kib",
                        "lifecycle_pass", "cleanup_retry_pass")
    for category in categories:
        owned = f"{category}_owned_peak_bytes"
        reserved = f"{category}_reserved_bytes"
        limit = MEMORY_LIMITS[category]
        if not (0 < production[owned] <= limit and 0 < production[reserved] <= limit):
            raise ValueError(f"invalid production memory measurement: {category}")
    category_owned_peaks = [production[key] for key in owned_keys[:-1]]
    if (not max(category_owned_peaks) <= production["aggregate_owned_peak_bytes"] <=
            sum(category_owned_peaks)
            or production["aggregate_reserved_bytes"] != sum(production[key] for key in balance_keys)
            or not 0 < production["export_pinned_disk_bytes"] < production["disk_peak_bytes"] <= GIB
            or not 0 < production["export_metadata_owned_bytes"] <= production["worker_owned_peak_bytes"]
            or production["snapshot_inline_bytes"] <= 0
            or not 0 < production["capture_owned_peak_bytes"] <= production["worker_owned_peak_bytes"]
            or production["capture_owned_peak_bytes"] * 8 >= production["borrowed_source_owned_bytes"]
            or production["maxrss_kib"] <= 0 or production["retained_after_bytes"] != 0
            or production["lifecycle_pass"] != 1 or production["cleanup_retry_pass"] != 1
            or (production["sample_rate"], production["frames"], production["streams"]) !=
            (48000, 16384, 15)):
        raise ValueError("invalid production lifetime or fixture measurement")
    data["production"] = production
    return data


def document(kind, text, sha, fixture, seconds, schema_version=None):
    if not re.fullmatch(r"[0-9a-f]{40}", sha):
        raise ValueError("invalid candidate SHA")
    if kind not in LATEST_SCHEMA:
        raise ValueError("invalid witness kind")
    version = LATEST_SCHEMA[kind] if schema_version is None else schema_version
    if kind == "storage" and type(seconds) is int and seconds > 0:
        if type(version) is not int or version != 1:
            raise ValueError("unsupported storage evidence schema")
        if not re.fullmatch(r"[0-9a-f]{64}(?:,[0-9a-f]{64},[0-9a-f]{64})?", fixture):
            raise ValueError("invalid storage fixture hashes")
        measurements = storage_metrics(text, seconds)
    elif kind == "preparation" and seconds is None and fixture == "full-2s":
        measurements = preparation_metrics(text, version)
    else:
        raise ValueError("invalid witness kind, duration or fixture")
    return {"schema_version": version, "sha": sha, "kind": kind, "verdict": "PASS",
            "fixture": fixture, "sample_rate_hz": 48000, "seconds": seconds,
            "log_sha256": hashlib.sha256(text.encode()).hexdigest(),
            "units": {"memory": "bytes", "disk": "bytes", "process_rss": "KiB"},
            "memory_limits_bytes": MEMORY_LIMITS, "production_disk_limit_bytes": GIB,
            "measurements": measurements}


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("kind", choices=("storage", "preparation"))
    parser.add_argument("log", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--seconds", type=int)
    parser.add_argument("--fixture", required=True)
    args = parser.parse_args()
    text = args.log.read_text()
    sha = subprocess.check_output(["git", "rev-parse", "HEAD"], text=True).strip()
    try:
        data = document(args.kind, text, sha, args.fixture, args.seconds)
    except (IndexError, TypeError, ValueError) as failure:
        parser.error(f"missing or invalid {args.kind} witness metrics: {failure}")
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(data, indent=2) + "\n")


if __name__ == "__main__":
    main()
