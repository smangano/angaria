#!/usr/bin/env python3
"""Reject incomplete or mislabeled focused guard evidence before reporting it.

These literal synthetic outputs exercise the collector, not Angaria transport.
Real framework assertions still run in the separately executed C++ guard binary.
"""
import itertools
import json
from pathlib import Path
import sys
import tempfile
import unittest
import xml.etree.ElementTree as ET

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "benchmarks"))
import completion_guard_study as study


def fixture(directory, linux=False):
    names = ["BufferedMessagingKeepsGateFileAndAllocationWorkOutOfBothHotPaths",
             "RepeatedEmptyPublicReceiveDoesNoHeapFileOrAdministrativeWork",
             "MultiInputSelectionKeepsAllocationNativeAndGateWorkOutOfHotPath",
             "ResumedMultiInputMessagingKeepsColdRecoveryWorkOutOfTheHotPath",
             "LossDiscoveryAndAnchorPositioningShareOneBoundedProbeWithoutHotResourceWork"]
    if linux:
        names += ["GetpidInterceptionObservesActualCalls", "LinuxHotMessagingAvoidsGetpidCallsInBothModes"]
    root = ET.Element("testsuites", tests=str(len(names)), failures="0", errors="0", disabled="0")
    for name in names:
        ET.SubElement(root, "testcase", name=name, classname="PublicRuntimePerformance", status="run", result="completed")
    ET.ElementTree(root).write(directory / "tests.xml")
    public = [dict(mode=mode, prior_history=history, scope="same-process cycles; not IPC latency", cycles_per_run=256,
                   warmup_cycles=history + 32,
                   runs=5, median_cycle_ns=1200, min_cycle_ns=1000, max_cycle_ns=1400, completed_cycles_per_second=1e9 / 1200)
              for mode, history in itertools.product(("none", "required"), (0, 128))]
    multi = [dict(policy=policy, acknowledgment=mode, shared_producer=shared, inputs=count, resumed_after_reopen=resumed,
                  completed=32 * count, nanoseconds_per_publication=1500, source_reopen_ns=100 if resumed else 0,
                  catch_up_ns=200 if resumed else 0, scope="same-process guard, not IPC latency; no timing threshold")
             for policy, mode, shared, count, resumed in itertools.product(
                 ("strict", "round_robin", "fair", "weighted_random"), ("none", "required"), (False, True), (1, 2, 4, 8), (False, True))]
    write_rows(directory, public, multi)
    return public, multi


def write_rows(directory, public, multi):
    (directory / "stdout.txt").write_text("".join(
        prefix + json.dumps(row) + "\n" for prefix, rows in
        (("PUBLIC_RUNTIME_PERFORMANCE ", public), ("MULTI_SOURCE_PERFORMANCE ", multi)) for row in rows))


class CompletionGuardEvidence(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.directory = Path(self.temporary.name)
        self.addCleanup(self.temporary.cleanup)

    def test_full_matrix_has_four_single_and_128_multi_input_observations(self):
        fixture(self.directory)
        result = study.parse_attempt(self.directory, False)
        self.assertEqual((len(result["public"]), len(result["multi"])), (4, 128))

    def test_linux_requires_actual_pid_interception_tests(self):
        fixture(self.directory)
        with self.assertRaises(ValueError):
            study.parse_attempt(self.directory, True)
        fixture(self.directory, linux=True)
        self.assertEqual(len(study.parse_attempt(self.directory, True)["multi"]), 128)

    def test_duplicate_cell_cannot_hide_an_omitted_policy_input_or_mode(self):
        public, multi = fixture(self.directory)
        multi[-1] = multi[0]
        write_rows(self.directory, public, multi)
        with self.assertRaises(ValueError):
            study.parse_attempt(self.directory, False)

    def test_boolean_cannot_impersonate_one_input(self):
        public, multi = fixture(self.directory)
        multi[0]["inputs"] = True
        write_rows(self.directory, public, multi)
        with self.assertRaises(ValueError):
            study.parse_attempt(self.directory, False)

    def test_failed_or_skipped_xml_is_rejected(self):
        fixture(self.directory)
        root = ET.parse(self.directory / "tests.xml")
        ET.SubElement(next(root.getroot().iter("testcase")), "failure")
        root.write(self.directory / "tests.xml")
        with self.assertRaises(ValueError):
            study.parse_attempt(self.directory, False)

    def test_ipc_label_and_nonfinite_timing_are_rejected(self):
        public, multi = fixture(self.directory)
        multi[0]["scope"] = "IPC latency"
        write_rows(self.directory, public, multi)
        with self.assertRaises(ValueError):
            study.parse_attempt(self.directory, False)
        public, multi = fixture(self.directory)
        multi[0]["nanoseconds_per_publication"] = float("nan")
        write_rows(self.directory, public, multi)
        with self.assertRaises(ValueError):
            study.parse_attempt(self.directory, False)

    def test_incomplete_public_cycle_population_is_rejected(self):
        public, multi = fixture(self.directory)
        write_rows(self.directory, public[:-1], multi)
        with self.assertRaises(ValueError):
            study.parse_attempt(self.directory, False)

    def test_measurement_and_warmup_counts_are_fixed(self):
        for field, value in (("cycles_per_run", 64), ("runs", 3), ("warmup_cycles", 31)):
            with self.subTest(field=field):
                public, multi = fixture(self.directory)
                public[0][field] = value
                write_rows(self.directory, public, multi)
                with self.assertRaises(ValueError):
                    study.parse_attempt(self.directory, False)

    def test_variant_commands_order_and_unchanged_runtime_are_bound(self):
        plan = [(1, 1, "baseline"), (2, 1, "candidate"), (3, 2, "candidate"),
                (4, 2, "baseline"), (5, 3, "baseline"), (6, 3, "candidate")]
        manifest = dict(attempts=[dict(attempt=n, pair=pair, variant=variant) for n, pair, variant in plan],
                        before={variant: dict(binary="/" + variant, source=dict(runtime_trees=dict(src="same", include="same")))
                                for variant in ("baseline", "candidate")})
        for number, _, variant in plan:
            directory = self.directory / f"attempt-{number:02d}"
            directory.mkdir()
            (directory / "command.json").write_text(json.dumps(["/" + variant, "--gtest_output=xml:/original/tests.xml"]))
        study.validate_requests(manifest, self.directory)
        path = self.directory / "attempt-01/command.json"
        path.write_text(json.dumps(["/candidate", "--gtest_output=xml:/original/tests.xml"]))
        with self.assertRaises(ValueError):
            study.validate_requests(manifest, self.directory)
        path.write_text(json.dumps(["/baseline", "--gtest_output=xml:/original/tests.xml"]))
        manifest["attempts"][0], manifest["attempts"][1] = manifest["attempts"][1], manifest["attempts"][0]
        with self.assertRaises(ValueError):
            study.validate_requests(manifest, self.directory)
        manifest["attempts"][0], manifest["attempts"][1] = manifest["attempts"][1], manifest["attempts"][0]
        manifest["before"]["candidate"]["source"]["runtime_trees"]["src"] = "changed"
        with self.assertRaises(ValueError):
            study.validate_requests(manifest, self.directory)


if __name__ == "__main__":
    unittest.main()
