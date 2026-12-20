#!/usr/bin/env python3
import unittest

from witness_metrics import document, storage_metrics

SHA = "a" * 40
MIB = 1024 ** 2
WORKER = 4_194_304
PCM = 8_403_424
TIMELINE = 4_067_680
METADATA = 14_118
AGGREGATE = WORKER + PCM + TIMELINE + METADATA
COMPONENTS = ("worker", "pcm", "timeline", "metadata")


def preparation_log(*, worker=WORKER, pcm=PCM, timeline=TIMELINE, metadata=METADATA,
                    aggregate=AGGREGATE, retained=0, maxrss=200, lifecycle=1,
                    cleanup=1, prep_retained=0, export_pinned=100, disk_peak=200):
    metadata_field = "" if metadata is None else f" metadata_reserved_bytes={metadata}"
    return (
        f"preparation_memory_witness=PASS maxrss_kib={maxrss}\n"
        "preparation_metrics sample_rate=48000 frames=96000 streams=15 generations=2 "
        "worker_non_pool_peak_bytes=40 pcm_resident_peak_bytes=32 "
        "timeline_resident_peak_bytes=16 aggregate_owned_peak_bytes=80 reserved_bytes=100 "
        f"retained_after_bytes={prep_retained} reserved_worker_bytes=45 "
        "reserved_pcm_bytes=35 reserved_timeline_bytes=20\n"
        "production_metrics sample_rate=48000 frames=16384 streams=15 "
        "worker_owned_peak_bytes=40 pcm_owned_peak_bytes=35 timeline_owned_peak_bytes=24 "
        "aggregate_owned_peak_bytes=90 "
        f"worker_reserved_bytes={worker} pcm_reserved_bytes={pcm} "
        f"timeline_reserved_bytes={timeline}{metadata_field} "
        f"aggregate_reserved_bytes={aggregate} disk_peak_bytes={disk_peak} "
        f"export_pinned_disk_bytes={export_pinned} export_metadata_owned_bytes=6 "
        "snapshot_inline_bytes=40 capture_owned_peak_bytes=16 "
        "borrowed_source_owned_bytes=192 "
        f"retained_after_bytes={retained} maxrss_kib={maxrss} "
        f"lifecycle_pass={lifecycle} cleanup_retry_pass={cleanup}\n"
    )


def balanced(**overrides):
    values = {"worker": WORKER, "pcm": PCM, "timeline": TIMELINE, "metadata": METADATA}
    values.update(overrides)
    values["aggregate"] = sum(values[key] for key in COMPONENTS)
    return values


def storage_log(*, valid_pitch_frames=8):
    return (
        "STORAGE_WITNESS=PASS\n"
        "production_quota_bytes=1073741824 requested_bytes=450 admission=1\n"
        "recorded_wav_frames=720000 looped_source_frames=14400000\n"
        "incremental_build_frames=16/12 builder_scratch_bytes=4 maxRSS_KiB=90\n"
        f"valid_pitch_frames={valid_pitch_frames}\n"
        "aggregate_quota_bytes=1073741824 dry_reserved_bytes=450 "
        "wet_requested_bytes=450 wet_admitted=1\n"
        "measured_pcm_payload_capacity_bytes=32 analysis_page_capacity_bytes=16 "
        "control_capacity_bytes=8 peak_reserved_disk_bytes=900 maxRSS_KiB=100\n"
    )


class PreparationSchemaTests(unittest.TestCase):
    def test_authentic_nonzero_metadata_passes(self):
        data = document("preparation", preparation_log(), SHA, "full-2s", None)
        self.assertEqual(data["schema_version"], 2)
        production = data["measurements"]["production"]
        self.assertEqual(production["metadata_reserved_bytes"], METADATA)
        self.assertEqual(production["aggregate_reserved_bytes"], 16_679_526)
        self.assertEqual(
            production["aggregate_reserved_bytes"],
            production["worker_reserved_bytes"] + production["pcm_reserved_bytes"] +
            production["timeline_reserved_bytes"] + production["metadata_reserved_bytes"])

    def test_zero_metadata_passes(self):
        data = document("preparation",
                        preparation_log(metadata=0, aggregate=WORKER + PCM + TIMELINE),
                        SHA, "full-2s", None)
        self.assertEqual(data["measurements"]["production"]["metadata_reserved_bytes"], 0)

    def test_inconsistent_aggregate_fails(self):
        with self.assertRaises(ValueError):
            document("preparation", preparation_log(aggregate=AGGREGATE + 1),
                     SHA, "full-2s", None)

    def test_missing_component_depends_on_schema_version(self):
        with self.assertRaises(ValueError):
            document("preparation", preparation_log(metadata=None), SHA, "full-2s", None)
        legacy = preparation_log(metadata=None, aggregate=WORKER + PCM + TIMELINE)
        data = document("preparation", legacy, SHA, "full-2s", None, 1)
        self.assertEqual(data["schema_version"], 1)
        self.assertNotIn("metadata_reserved_bytes", data["measurements"]["production"])
        with self.assertRaises(ValueError):
            document("preparation", preparation_log(metadata=None), SHA, "full-2s", None, 1)

    def test_negative_or_invalid_values_fail(self):
        for key in COMPONENTS:
            with self.subTest(key=key), self.assertRaises(ValueError):
                document("preparation", preparation_log(**{key: -1}), SHA, "full-2s", None)

    def test_metadata_requires_one_complete_integer_token(self):
        valid = preparation_log()
        malformed = (
            valid.replace("metadata_reserved_bytes=14118",
                          "metadata_reserved_bytes=14118.5"),
            valid.replace("metadata_reserved_bytes=14118",
                          "metadata_reserved_bytes=14118-5"),
            valid.replace("metadata_reserved_bytes=14118",
                          "metadata_reserved_bytes=-1 metadata_reserved_bytes=14118"),
            valid.replace("metadata_reserved_bytes=14118",
                          "metadata_reserved_bytes=14118 metadata_reserved_bytes=14118"),
        )
        for text in malformed:
            with self.subTest(text=text.split("metadata_reserved_bytes=", 1)[1].split()[0]):
                with self.assertRaises(ValueError):
                    document("preparation", text, SHA, "full-2s", None)

    def test_duplicate_required_numeric_field_fails_even_when_equal(self):
        text = preparation_log().replace(
            "worker_reserved_bytes=4194304",
            "worker_reserved_bytes=4194304 worker_reserved_bytes=4194304")
        with self.assertRaises(ValueError):
            document("preparation", text, SHA, "full-2s", None)

    def test_unknown_schema_version_fails(self):
        with self.assertRaises(ValueError):
            document("preparation", preparation_log(), SHA, "full-2s", None, 3)

    def test_category_limit_violations_fail(self):
        for key, limit in (("worker", 128 * MIB), ("pcm", 64 * MIB),
                           ("timeline", 32 * MIB)):
            with self.subTest(key=key), self.assertRaises(ValueError):
                document("preparation", preparation_log(**balanced(**{key: limit + 1})),
                         SHA, "full-2s", None)

    def test_aggregate_limit_violation_fails(self):
        metadata = 224 * MIB + 1 - WORKER - PCM - TIMELINE
        with self.assertRaises(ValueError):
            document("preparation",
                     preparation_log(metadata=metadata, aggregate=224 * MIB + 1),
                     SHA, "full-2s", None)

    def test_ownership_and_release_checks_remain_effective(self):
        cases = (
            {"retained": 1},
            {"prep_retained": 1},
            {"lifecycle": 0},
            {"cleanup": 0},
            {"export_pinned": 200, "disk_peak": 200},
        )
        for case in cases:
            with self.subTest(case=case), self.assertRaises(ValueError):
                document("preparation", preparation_log(**case), SHA, "full-2s", None)


class StorageMetricsTests(unittest.TestCase):
    def test_valid_storage_metrics_pass(self):
        data = storage_metrics(storage_log(), 300)
        self.assertEqual(data["valid_pitch_frames"], 8)
        self.assertEqual(data["modulation_frames"], 16)
        self.assertEqual(data["harmonic_frames"], 12)

    def test_required_storage_metrics_are_strict_integer_tokens(self):
        valid = storage_log()
        malformed = (
            valid.replace("valid_pitch_frames=8", "valid_pitch_frames=8.5"),
            valid.replace("valid_pitch_frames=8", "valid_pitch_frames=8-5"),
            valid.replace("valid_pitch_frames=8", "valid_pitch_frames=8 valid_pitch_frames=8"),
            valid.replace("incremental_build_frames=16/12",
                          "incremental_build_frames=16/12x"),
        )
        for text in malformed:
            with self.subTest(text=text):
                with self.assertRaises(ValueError):
                    storage_metrics(text, 300)

    def test_zero_pitch_frames_remains_invalid(self):
        with self.assertRaises(ValueError):
            storage_metrics(storage_log(valid_pitch_frames=0), 300)


if __name__ == "__main__":
    unittest.main()
