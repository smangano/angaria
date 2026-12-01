#!/usr/bin/env python3
"""Synthetic evidence qualification, independent of timing a live transport.

Each fixture records original actor transcripts and literal wire rows. Mutations
show that skipped delivery cannot masquerade as completed messages, acknowledged
processing, payload integrity or an omitted unfavorable attempt.
"""
import json
from pathlib import Path
import struct
import sys
import tempfile
import unittest

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "benchmarks"))
import loss_study as study


def json_file(path, value):
    path.write_text(json.dumps(value) + "\n")


def raw_file(path, rows):
    # Explicit framing does not reuse the production sidecar writer/reader.
    path.write_bytes(b"ANGLOSS1" + struct.pack("<Q", len(rows)) +
                     b"".join(struct.pack("<12Q", *row) for row in rows))


def fixture(directory, profile="loss-required", producer_start=100, consumer_start=101):
    case = dict(inputs=1, messages=3, warmup=1, payload_bytes=64, ring_slots=1,
                consumer_delay_ms=0, budget_ms=60000)
    request = dict(attempt=1, case="fixture", profile=profile, rotation=1, position=1)
    setup = dict(event="SETUP", role="setup", pid=100, version="0.5.7")
    controls = [dict(kind="start", worker="setup", pid=100),
                dict(kind="start", worker="producer", pid=101),
                dict(kind="start", worker="consumer", pid=102)]
    done = {}
    for role, pid in (("producer", 101), ("consumer", 102)):
        records = [dict(event=event, role=role, pid=pid, version="0.5.7") for event in ("READY", "WARM", "DONE")]
        records[-1].update(t0_ns=100, active_start_ns=producer_start if role == "producer" else consumer_start,
                           end_ns=150 if role == "producer" else 170, cpu_ns=10)
        done[role] = records[-1]
        (directory / (role + ".stdout.txt")).write_text("".join(json.dumps(row) + "\n" for row in records))
        controls.extend(dict(kind="event", worker=role, value=event) for event in records)
        controls.extend([dict(kind="command", worker=role, value="WARMUP", sent_ns=1),
                         dict(kind="command", worker=role, value="START 100", sent_ns=99),
                         dict(kind="command", worker=role, value="FINISH", sent_ns=180),
                         dict(kind="exit", worker=role, returncode=0)])
    (directory / "control.jsonl").write_text("".join(json.dumps(row) + "\n" for row in controls))
    json_file(directory / "setup.json", setup)
    json_file(directory / "setup.stdout.txt", setup)
    json_file(directory / "done.json", done)
    json_file(directory / "affinity.json", dict(requested=None, observed=None))
    accepted = []
    for sequence, start in ((1, 10), (2, 110), (3, 120), (4, 130)):
        # Independently construct the expected packet and its FNV-1a hash.
        packet = struct.pack("<5Q", 0x414E47414C4F5331, 0, sequence, start, 64)
        packet += bytes((sequence * 31 + offset) & 255 for offset in range(40, 64))
        digest = 14695981039346656037
        for byte in packet:
            digest = ((digest ^ byte) * 1099511628211) & 0xffffffffffffffff
        accepted.append([2, 0, sequence, sequence, start, start + 1, 0, sequence, 1, digest, 0, 0])
    acknowledged = profile.endswith("-required")
    received = [[0, 0, 1, 1, 10, 20, 21 if acknowledged else 0, 1, 1, accepted[0][9], 1, 0],
                [1, 0, 2, 3, 0, 150, 0, 0, 0, 0, 1, 0],
                [0, 0, 4, 4, 130, 160, 165 if acknowledged else 0, 4, 1, accepted[3][9], 2, 0]]
    raw_file(directory / "producer.bin", accepted)
    raw_file(directory / "consumer.bin", received)
    return request, case, accepted, received


class LossEvidence(unittest.TestCase):
    def test_default_plan_keeps_all_controls_and_rotated_positions(self):
        cases, attempts = study.plan()
        self.assertEqual(len(cases), 4)
        self.assertEqual(len(attempts), 60)
        for name in cases:
            for profile in study.PROFILES:
                self.assertEqual(sum(item["case"] == name and item["profile"] == profile for item in attempts), 3)
        self.assertNotEqual(attempts[0]["profile"], attempts[5]["profile"])

    def test_accounting_separates_delivered_messages_and_resolved_loss(self):
        for profile in ("loss-required", "loss-none"):
            with self.subTest(profile=profile), tempfile.TemporaryDirectory() as temporary:
                directory = Path(temporary)
                request, case, _, _ = fixture(directory, profile)
                report = study.validate_attempt(directory, request, case, "0.5.7")
                self.assertEqual((report["accepted"], report["delivered"], report["lost"]), (3, 1, 2))
                self.assertEqual(report["per_input"][0]["delivery_latency"]["maximum_ns"], 30)
                self.assertNotIn("p99_ns", report["per_input"][0]["delivery_latency"])
                self.assertLess(report["delivered_per_second"], report["accepted_per_second"])
                self.assertEqual(report["per_input"][0]["completion_latency"] is not None, profile.endswith("-required"))

    def test_missing_overlapping_and_forged_processing_rows_fail(self):
        def missing(rows):
            rows.pop(1)
        def overlap(rows):
            rows[1][2] = 1
        def falsely_acknowledged(rows):
            rows[1][6] = 151
        for mutation in (missing, overlap, falsely_acknowledged):
            with self.subTest(mutation=mutation.__name__), tempfile.TemporaryDirectory() as temporary:
                directory = Path(temporary)
                request, case, _, rows = fixture(directory)
                mutation(rows)
                raw_file(directory / "consumer.bin", rows)
                with self.assertRaises(ValueError):
                    study.validate_attempt(directory, request, case, "0.5.7")

    def test_gap_cannot_remove_its_protected_anchor(self):
        with tempfile.TemporaryDirectory() as temporary:
            directory = Path(temporary)
            request, case, _, rows = fixture(directory)
            rows[1][3] = 4
            rows.pop()
            raw_file(directory / "consumer.bin", rows)
            with self.assertRaisesRegex(ValueError, "resume message"):
                study.validate_attempt(directory, request, case, "0.5.7")

    def test_reliable_transport_cannot_silently_adopt_gap_accounting(self):
        for profile in ("recover-required", "nanomsg"):
            with self.subTest(profile=profile), tempfile.TemporaryDirectory() as temporary:
                directory = Path(temporary)
                request, case, _, _ = fixture(directory, profile)
                with self.assertRaisesRegex(ValueError, "Non-loss"):
                    study.validate_attempt(directory, request, case, "0.5.7")

    def test_matching_false_hashes_do_not_replace_byte_validation(self):
        with tempfile.TemporaryDirectory() as temporary:
            directory = Path(temporary)
            request, case, accepted, received = fixture(directory)
            accepted[-1][9] ^= 1
            received[-1][9] = accepted[-1][9]
            raw_file(directory / "producer.bin", accepted)
            raw_file(directory / "consumer.bin", received)
            with self.assertRaisesRegex(ValueError, "exact bytes"):
                study.validate_attempt(directory, request, case, "0.5.7")

    def test_derived_report_cannot_override_original_actor_clock(self):
        with tempfile.TemporaryDirectory() as temporary:
            directory = Path(temporary)
            request, case, _, _ = fixture(directory)
            done = json.loads((directory / "done.json").read_text())
            done["consumer"]["end_ns"] = 1000
            json_file(directory / "done.json", done)
            with self.assertRaisesRegex(ValueError, "original stdout"):
                study.validate_attempt(directory, request, case, "0.5.7")

    def test_acknowledgment_cannot_finish_after_its_consumer(self):
        with tempfile.TemporaryDirectory() as temporary:
            directory = Path(temporary)
            request, case, _, rows = fixture(directory)
            rows[-1][6] = 171  # Consumer DONE is 170, even though receive was 160.
            raw_file(directory / "consumer.bin", rows)
            with self.assertRaisesRegex(ValueError, "acknowledgment"):
                study.validate_attempt(directory, request, case, "0.5.7")

    def test_warmup_rows_cannot_leak_across_the_measured_barrier(self):
        for event in ("publication", "receive", "acknowledgment"):
            with self.subTest(event=event), tempfile.TemporaryDirectory() as temporary:
                directory = Path(temporary)
                request, case, accepted, received = fixture(directory)
                if event == "publication":
                    accepted[0][5] = 101  # t0 is 100.
                elif event == "receive":
                    received[0][5:7] = [101, 102]
                else:
                    received[0][6] = 101
                raw_file(directory / "producer.bin", accepted)
                raw_file(directory / "consumer.bin", received)
                with self.assertRaisesRegex(ValueError, "Warmup"):
                    study.validate_attempt(directory, request, case, "0.5.7")

    def test_measured_messages_and_gaps_follow_the_actual_active_start(self):
        for actor in ("producer", "consumer"):
            with self.subTest(actor=actor), tempfile.TemporaryDirectory() as temporary:
                directory = Path(temporary)
                # The original actor transcript is internally consistent, but
                # one sidecar result precedes that actor's reported active phase.
                request, case, _, _ = fixture(directory,
                    producer_start=115 if actor == "producer" else 100,
                    consumer_start=151 if actor == "consumer" else 101)
                with self.assertRaisesRegex(ValueError, "active " + actor):
                    study.validate_attempt(directory, request, case, "0.5.7")

    def test_original_actor_clock_must_include_the_configured_delay(self):
        with tempfile.TemporaryDirectory() as temporary:
            directory = Path(temporary)
            request, case, _, _ = fixture(directory)
            case["consumer_delay_ms"] = 1  # Original active start is only t0 + 1 ns.
            with self.assertRaisesRegex(ValueError, "configured delay"):
                study.validate_attempt(directory, request, case, "0.5.7")

    def test_single_actor_operations_cannot_overlap_their_prior_completion(self):
        for actor in ("producer", "consumer"):
            with self.subTest(actor=actor), tempfile.TemporaryDirectory() as temporary:
                directory = Path(temporary)
                request, case, accepted, received = fixture(directory)
                if actor == "producer":
                    accepted[1][5] = 125  # Next send starts at 120.
                else:
                    received[1][5] = 20  # Prior warmup ACK finishes at 21.
                raw_file(directory / "producer.bin", accepted)
                raw_file(directory / "consumer.bin", received)
                with self.assertRaises(ValueError):
                    study.validate_attempt(directory, request, case, "0.5.7")

    def test_gap_anchor_must_already_have_started_acceptance(self):
        with tempfile.TemporaryDirectory() as temporary:
            directory = Path(temporary)
            request, case, _, received = fixture(directory)
            received[1][5] = 125  # Anchor publication starts at 130.
            raw_file(directory / "consumer.bin", received)
            with self.assertRaisesRegex(ValueError, "resume anchor"):
                study.validate_attempt(directory, request, case, "0.5.7")

    def test_sidecar_truncation_and_extra_bytes_fail(self):
        with tempfile.TemporaryDirectory() as temporary:
            directory = Path(temporary)
            fixture(directory)
            path = directory / "consumer.bin"
            valid = path.read_bytes()
            for damaged in (valid[:-1], valid + b"\0"):
                path.write_bytes(damaged)
                with self.assertRaisesRegex(ValueError, "Truncated or extended"):
                    study.raw_rows(path)

    def test_invalid_bounds_and_duplicate_profiles_do_not_create_a_plan(self):
        for arguments in (dict(inputs=[0]), dict(delays=[-1]), dict(messages=0),
                          dict(payload_bytes=65), dict(profiles=["loss-none", "loss-none"])):
            with self.subTest(arguments=arguments), self.assertRaises(ValueError):
                study.plan(**arguments)


if __name__ == "__main__":
    unittest.main()
