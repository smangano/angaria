#!/usr/bin/env python3
"""Small independent evidence fixtures for the million-message collection.

The public collection plan is fixed at one million measured messages. These
literal miniature sidecars test its framing, topology and accounting without
allocating a million Python row objects in a unit test.
"""
import json
from pathlib import Path
import struct
import sys
import tempfile
import unittest

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "benchmarks"))
import matched_input_study as study


def json_file(path, value):
    path.write_text(json.dumps(value) + "\n")


def raw_file(path, rows):
    path.write_bytes(b"ANGLOSS1" + struct.pack("<Q", len(rows)) +
                     b"".join(struct.pack("<12Q", *row) for row in rows))


def fixture(directory, profile="recover-required", inputs=2, producer_end=1000009000):
    case = dict(inputs=inputs, messages=2, warmup=1, payload_bytes=64, ring_slots=64,
                consumer_delay_ms=0, budget_ms=60000, nanomsg_topology="separate")
    request = dict(attempt=1, case="miniature", profile=profile, rotation=1, position=1, case_position=1)
    setup = dict(event="SETUP", role="setup", pid=100, version="0.5.7")
    controls, done = [], {}
    for role, pid in (("setup", 100), ("producer", 101), ("consumer", 102)):
        # Literal names and values deliberately do not use the collector's
        # argument builder. Every role must bind the same effective workload.
        command = ["/benchmark/program", "--role", role, "--profile", profile, "--directory", "/fixture/session",
                   "--inputs", str(inputs), "--messages", "2", "--warmup", "1", "--payload-bytes", "64",
                   "--ring-slots", "64", "--consumer-delay-ms", "0", "--budget-ms", "60000",
                   "--nanomsg-topology", "separate"]
        if role != "setup":
            command += ["--output", "/fixture/output/" + role + ".bin"]
        controls.append(dict(kind="start", worker=role, pid=pid, argv=command))
        json_file(directory / ("setup.command.json" if role == "setup" else role + ".command.json"), command)
        if role == "setup":
            continue
        ready = dict(event="READY", role=role, pid=pid, version="0.5.7", logical_inputs=inputs)
        if profile == "nanomsg":
            ready.update(nanomsg_topology="separate", nanomsg_push_sockets=inputs, nanomsg_pull_sockets=1,
                         nanomsg_connections=inputs, nanomsg_buffer_bytes=131072)
        warm = dict(event="WARM", role=role, pid=pid, version="0.5.7")
        finish = dict(event="DONE", role=role, pid=pid, version="0.5.7", t0_ns=1000000000,
                      active_start_ns=1000001000 if role == "producer" else 1000002000,
                      end_ns=producer_end if role == "producer" else 1000010000, cpu_ns=4000)
        records = [ready, warm, finish]
        (directory / (role + ".stdout.txt")).write_text("".join(json.dumps(item) + "\n" for item in records))
        controls.extend(dict(kind="event", worker=role, value=item) for item in records)
        controls.extend([dict(kind="command", worker=role, value="WARMUP", sent_ns=1),
                         dict(kind="command", worker=role, value="START 1000000000", sent_ns=999999000),
                         dict(kind="command", worker=role, value="FINISH", sent_ns=1000030000),
                         dict(kind="exit", worker=role, returncode=0)])
        done[role] = finish
    (directory / "control.jsonl").write_text("".join(json.dumps(item) + "\n" for item in controls))
    json_file(directory / "setup.json", setup)
    json_file(directory / "setup.stdout.txt", setup)
    json_file(directory / "done.json", done)
    json_file(directory / "affinity.json", dict(requested=None, observed=None))
    accepted, received, stage_ordinals = [], [], [0, 0]
    for sequence in range(1, 4):
        for input_id in range(inputs):
            ordinal = len(accepted) + 1
            start = 100 + ordinal * 10 if sequence == 1 else 1000003000 + ordinal * 100
            publication = sequence if profile == "nanomsg" else ordinal
            packet = struct.pack("<5Q", 0x414E47414C4F5331, input_id, sequence, start, 64)
            packet += bytes((input_id * 17 + sequence * 31 + offset) & 255 for offset in range(40, 64))
            digest = 14695981039346656037
            for byte in packet:
                digest = ((digest ^ byte) * 1099511628211) & 0xffffffffffffffff
            accepted.append([2, input_id, sequence, sequence, start, start + 10, 0, publication, 1, digest, 0, 0])
            stage = int(sequence > 1)
            stage_ordinals[stage] += 1
            observed = start + 50
            received.append([0, input_id, sequence, sequence, start, observed,
                             observed + 5 if profile.endswith("-required") else 0,
                             publication, 1, digest, stage_ordinals[stage], 0])
    raw_file(directory / "producer.bin", accepted)
    raw_file(directory / "consumer.bin", received)
    return request, case, accepted, received


def edit_ready(directory, role, update):
    records = [json.loads(line) for line in (directory / (role + ".stdout.txt")).read_text().splitlines()]
    records[0].update(update)
    (directory / (role + ".stdout.txt")).write_text("".join(json.dumps(item) + "\n" for item in records))
    control = [json.loads(line) for line in (directory / "control.jsonl").read_text().splitlines()]
    for item in control:
        if item["kind"] == "event" and item["worker"] == role and item["value"]["event"] == "READY":
            item["value"] = records[0]
    (directory / "control.jsonl").write_text("".join(json.dumps(item) + "\n" for item in control))


class MatchedInputEvidence(unittest.TestCase):
    def test_fixed_total_and_cyclic_positions_are_balanced(self):
        cases, attempts = study.plan()
        self.assertEqual(len(attempts), 36)
        for case_name, case in cases.items():
            self.assertEqual(case["messages"] * case["inputs"], 1048576)
            self.assertEqual(case["warmup"] * case["inputs"], 8192)
            self.assertEqual(case["nanomsg_topology"], "separate")
            for profile in study.PROFILES:
                selected = [item for item in attempts if item["case"] == case_name and item["profile"] == profile]
                self.assertEqual(len(selected), 6)
                for position in (1, 2, 3):
                    self.assertEqual(sum(item["position"] == position for item in selected), 2)
            self.assertEqual(sum(item["case_position"] == 1 for item in attempts if item["case"] == case_name), 9)

    def test_workload_or_profile_changes_cannot_silently_relabel_the_fixed_plan(self):
        for change in (dict(total_messages=1048577), dict(total_warmup=8193), dict(inputs=[1]),
                       dict(inputs=[True, 2]), dict(rotations=3), dict(profiles=["nanomsg"]),
                       dict(payload_bytes=128), dict(ring_slots=128), dict(budget_ms=120000)):
            with self.subTest(change=change), self.assertRaises(ValueError):
                study.plan(**change)

    def test_all_profiles_and_input_counts_have_exact_verified_populations(self):
        for profile in study.PROFILES:
            for inputs in (1, 2):
                with self.subTest(profile=profile, inputs=inputs), tempfile.TemporaryDirectory() as temporary:
                    directory = Path(temporary)
                    request, case, _, _ = fixture(directory, profile, inputs)
                    report = study.validate_attempt(directory, request, case, "0.5.7", "/benchmark/program")
                    self.assertEqual((report["accepted"], report["delivered"], report["lost"]), (2 * inputs, 2 * inputs, 0))
                    self.assertEqual(report["pair_interval_ns"], 9000)
                    self.assertAlmostEqual(report["pair_delivered_per_second"], 2 * inputs * 1e9 / 9000)
                    for item in report["per_input"]:
                        self.assertEqual(item["delivery_latency"]["count"], 2)
                        self.assertEqual(item["delivery_latency"]["p50_ns"], 50)
                        self.assertEqual(item["completion_latency"] is not None, profile.endswith("-required"))

    def test_pair_completion_includes_a_later_producer_send_return(self):
        with tempfile.TemporaryDirectory() as temporary:
            directory = Path(temporary)
            request, case, _, _ = fixture(directory, producer_end=1000020000)
            report = study.validate_attempt(directory, request, case, "0.5.7")
            self.assertEqual(report["pair_interval_ns"], 19000)
            self.assertEqual(report["consumer_completion_interval_ns"], 9000)
            self.assertLess(report["pair_delivered_per_second"], report["consumer_completed_per_second"])

    def test_an_unbound_actor_clock_cannot_change_the_completion_interval(self):
        with tempfile.TemporaryDirectory() as temporary:
            directory = Path(temporary)
            request, case, _, _ = fixture(directory)
            done = json.loads((directory / "done.json").read_text())
            done["unrelated"] = dict(active_start_ns=1, end_ns=2000000000)
            json_file(directory / "done.json", done)
            with self.assertRaisesRegex(ValueError, "actor population"):
                study.validate_attempt(directory, request, case, "0.5.7")

    def test_two_tagged_inputs_on_one_nanomsg_pipe_are_rejected(self):
        for update in (dict(nanomsg_topology="multiplexed"), dict(nanomsg_push_sockets=1),
                       dict(nanomsg_pull_sockets=2), dict(nanomsg_connections=1),
                       dict(nanomsg_buffer_bytes=65536), dict(logical_inputs=1)):
            with self.subTest(update=update), tempfile.TemporaryDirectory() as temporary:
                directory = Path(temporary)
                request, case, _, _ = fixture(directory, "nanomsg", 2)
                edit_ready(directory, "producer", update)
                with self.assertRaisesRegex(ValueError, "READY"):
                    study.validate_attempt(directory, request, case, "0.5.7")

    def test_original_command_must_bind_the_actual_topology_and_workload(self):
        for option, changed in (("--nanomsg-topology", "multiplexed"), ("--messages", "3")):
            with self.subTest(option=option), tempfile.TemporaryDirectory() as temporary:
                directory = Path(temporary)
                request, case, _, _ = fixture(directory, "nanomsg")
                command = json.loads((directory / "producer.command.json").read_text())
                command[command.index(option) + 1] = changed
                json_file(directory / "producer.command.json", command)
                control = [json.loads(line) for line in (directory / "control.jsonl").read_text().splitlines()]
                next(item for item in control if item["kind"] == "start" and item["worker"] == "producer")["argv"] = command
                (directory / "control.jsonl").write_text("".join(json.dumps(item) + "\n" for item in control))
                with self.assertRaisesRegex(ValueError, "arguments"):
                    study.validate_attempt(directory, request, case, "0.5.7")

    def test_gap_duplicate_or_missing_message_cannot_count_as_completed(self):
        for damage in ("gap", "duplicate", "missing"):
            with self.subTest(damage=damage), tempfile.TemporaryDirectory() as temporary:
                directory = Path(temporary)
                request, case, _, received = fixture(directory)
                if damage == "gap":
                    received[-1][0] = 1
                elif damage == "duplicate":
                    received[-1][2:4] = [2, 2]
                else:
                    received.pop()
                raw_file(directory / "consumer.bin", received)
                with self.assertRaises(ValueError):
                    study.validate_attempt(directory, request, case, "0.5.7")

    def test_matching_false_hashes_do_not_replace_independent_byte_validation(self):
        with tempfile.TemporaryDirectory() as temporary:
            directory = Path(temporary)
            request, case, accepted, received = fixture(directory)
            accepted[-1][9] ^= 1
            received[-1][9] = accepted[-1][9]
            raw_file(directory / "producer.bin", accepted)
            raw_file(directory / "consumer.bin", received)
            with self.assertRaisesRegex(ValueError, "exact bytes"):
                study.validate_attempt(directory, request, case, "0.5.7")

    def test_acknowledgment_and_warmup_are_bounded_by_actual_actor_clocks(self):
        for damage in ("late_ack", "warmup"):
            with self.subTest(damage=damage), tempfile.TemporaryDirectory() as temporary:
                directory = Path(temporary)
                request, case, _, received = fixture(directory)
                received[-1 if damage == "late_ack" else 0][6] = 1000010001 if damage == "late_ack" else 1000000001
                raw_file(directory / "consumer.bin", received)
                with self.assertRaises(ValueError):
                    study.validate_attempt(directory, request, case, "0.5.7")

    def test_sidecar_reader_checks_exact_framing_without_retaining_a_row_list(self):
        with tempfile.TemporaryDirectory() as temporary:
            directory = Path(temporary)
            fixture(directory)
            path = directory / "producer.bin"
            original = path.read_bytes()
            with study.MappedRows(path) as rows:
                self.assertEqual(len(rows), 6)
                self.assertEqual(rows[0][2], 1)
                self.assertEqual(sum(1 for _ in rows), 6)
            for damaged in (original[:-1], original + b"\0", b""):
                path.write_bytes(damaged)
                with self.assertRaises(ValueError), study.MappedRows(path):
                    pass

    def test_verified_compression_preserves_original_attempt_before_dropping_duplicate(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            original = root / "attempt-0001"
            original.mkdir()
            fixture(original)
            (root / "raw").mkdir()
            path, digest = study.archive_verified_attempt(original, root, 1)
            self.assertFalse(original.exists())
            self.assertEqual(study.sha256(root / path), digest)
            restored = root / "restored"
            restored.mkdir()
            study.loss.source.extract_attempt(root / path, restored)
            with study.MappedRows(restored / "producer.bin") as rows:
                self.assertEqual(len(rows), 6)
            with self.assertRaisesRegex(ValueError, "already exists"):
                study.archive_verified_attempt(restored, root, 1)

    def test_collection_and_reconstruction_require_the_same_frozen_identity(self):
        # Summarizing already validated reports must retain the same source and
        # executable identity checks as later reconstruction from archives.
        manifest = dict(source={"commit": "frozen", "sha256": {"collector": "original"}},
                        source_after={"commit": "frozen", "sha256": {"collector": "original"}},
                        executable_sha256_before="binary", executable_sha256_after="binary",
                        build={"sha256": {"executable": "binary"}})
        study.require_frozen_identity(manifest)
        for changed in ("source", "executable_sha256_before", "executable_sha256_after", "build"):
            with self.subTest(changed=changed):
                damaged = json.loads(json.dumps(manifest))
                if changed == "source":
                    damaged[changed]["sha256"]["collector"] = "changed"
                elif changed == "build":
                    damaged[changed]["sha256"]["executable"] = "changed"
                else:
                    damaged[changed] = "changed"
                with self.assertRaisesRegex(ValueError, "Source/executable changed"):
                    study.require_frozen_identity(damaged)


if __name__ == "__main__":
    unittest.main()
