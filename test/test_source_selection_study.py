#!/usr/bin/env python3
"""Evidence checks for the multi-process benchmark, without timing a transport.

The synthetic actors below are intentionally independent of the C++ encoder.
They demonstrate the retained clock/identity contract and make damaged archives
fail verification instead of silently contributing an attractive plot.
"""
import argparse
import json
from pathlib import Path
import struct
import tarfile
import io
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "benchmarks"))
import source_selection_study as study
import tune_segment_size
import tier2_transport_ab

DEPENDENCY = dict(nanomsg_version="1.3.0", nanomsg_commit="73e89d2ca28d11cbd39bb15e8d2e1edeb7eec68a",
                  nanomsg_archive_sha256="acf65c0ef312f431aa3c4cb114326781c999ec0c977067f3a1f0c81b5ec8710f")


def json_file(path, value):
    path.write_text(json.dumps(value) + "\n")


def raw_file(path, rows):
    # Literal framing and little-endian words do not call the production reader.
    path.write_bytes(b"ANGASRC1" + struct.pack("<Q", len(rows)) + b"".join(struct.pack("<12Q", *row) for row in rows))


def fixture(directory, profile="rr-required", layout="distinct", skew=None, random_seed=None):
    case = dict(inputs=2, layout=layout, messages=2, warmup=1, payload_bytes=64, ring_slots=8, budget_ms=60000)
    if skew is not None:
        case["skew"] = skew
    if random_seed is not None:
        case["random_seed"] = random_seed
    # With a 4:1 measured offer ratio, two messages on input 0 and one
    # rounded-up message on input 1 exercise differing raw stream lengths.
    measured = (2, 1) if skew == 4 else (2, 2)
    request = dict(attempt=1, case="fixture", profile=profile, round=1, position=1)
    public, ack = profile != "nanomsg", profile.endswith("required")
    names = ["consumer", *["producer-" + str(i) for i in range(2 if layout == "distinct" else 1)]]
    actors = dict(ready={}, warm={}, done={}, t0_ns=1000)
    session = (1, 2) if public else (0, 0)
    def event(name, stage):
        role = name if name in ("setup", "consumer") else "producer"
        actor = 0 if role != "producer" else int(name.split("-")[1])
        pid = 10 if name == "setup" else 20 if role == "consumer" else 30 + actor
        task = (2 if role == "consumer" else 3 + actor) if public and role != "setup" else 0
        value = dict(case, event=stage, role=role, actor=actor, profile=profile, pid=pid, version="0.5.2",
                     clock="CLOCK_MONOTONIC", clock_resolution_ns=1, session_high=session[0], session_low=session[1],
                     task=task, incarnation=1 if task else 0, socket_buffer_bytes=131072, row_bytes=96,
                     instrumentation_enabled=False, **DEPENDENCY)
        if stage == "DONE":
            value.update(phase_start_ns=1010, phase_end_ns=10000, t0_ns=1000,
                         measured_count=sum(measured) if role == "consumer" or layout == "shared" else measured[actor],
                         acknowledgments=sum(measured) if role == "consumer" and ack else 0,
                         user_ns=1000, system_ns=100, minor_faults=0, major_faults=0)
        return value
    actors["setup"] = event("setup", "SETUP")
    for name in names:
        for stage, label in (("ready", "READY"), ("warm", "WARM"), ("done", "DONE")):
            actors[stage][name] = event(name, label)
    controls = []
    commands = {}
    # Retain real-looking independent process commands, output and barriers.
    for name in ["setup", *names]:
        role = name if name in ("setup", "consumer") else "producer"
        actor = 0 if role != "producer" else int(name.split("-")[1])
        args = study.command("/candidate/benchmark", role, profile, case, Path("/tmp/live-session"),
                             None if role == "setup" else directory / (name + ".samples.bin"), actor)
        commands[name] = args
        json_file(directory / (name + ".command.json"), args)
        (directory / (name + ".stderr.txt")).write_bytes(b"")
        if name == "setup":
            events = [actors["setup"]]
        else:
            events = [actors[stage][name] for stage in ("ready", "warm", "done")]
        (directory / (name + ".stdout.txt")).write_text("".join(json.dumps(row) + "\n" for row in events))
    controls.append(dict(kind="start", worker="setup", pid=10, argv=commands["setup"], observed_ns=1))
    controls.append(dict(kind="exit", worker="setup", returncode=0, observed_ns=2))
    for i, name in enumerate(names):
        controls.append(dict(kind="start", worker=name, pid=actors["ready"][name]["pid"], argv=commands[name], observed_ns=3+i))
    for name in names:
        controls.append(dict(kind="event", worker=name, value=actors["ready"][name], observed_ns=20))
    for name in names:
        controls.append(dict(kind="command", worker=name, value="PRELOAD", sent_ns=30))
    for name in names:
        controls.append(dict(kind="event", worker=name, value=actors["warm"][name], observed_ns=900))
    for name in names:
        controls.append(dict(kind="command", worker=name, value="START 1000", sent_ns=950))
    for name in names:
        controls.append(dict(kind="event", worker=name, value=actors["done"][name], observed_ns=11000))
    for name in names:
        controls.append(dict(kind="command", worker=name, value="FINISH", sent_ns=11500))
    for name in names:
        controls.append(dict(kind="exit", worker=name, returncode=0, observed_ns=12000))
    for name in names:
        controls.append(dict(kind="cleanup", worker=name, returncode=0))
    (directory / "control.jsonl").write_text("".join(json.dumps(row) + "\n" for row in controls))
    json_file(directory / "setup.json", actors["setup"])
    json_file(directory / "actors.json", actors)
    producer_rows = {name: [] for name in names if name != "consumer"}
    consumer_rows = []
    for sequence in (1, 2, 3):
        for index in range(2):
            if sequence > 1 + measured[index]:
                continue
            logical = 100 + index * 10 if sequence == 1 else 1100 + (sequence - 2) * 200 + index * 20
            name = "producer-" + str(index if layout == "distinct" else 0)
            publication = (len(producer_rows[name]) + 1) if public else 0
            incarnation = 1 if public else 0
            # Independent payload construction/FNV, rather than calling packet_hash.
            payload = struct.pack("<5Q", 0x414E475351534D31, index, sequence, logical, 1)
            payload += bytes((index * 17 + sequence * 31 + offset) & 255 for offset in range(40, 64))
            digest = 14695981039346656037
            for byte in payload:
                digest = ((digest ^ byte) * 1099511628211) & 0xffffffffffffffff
            producer_rows[name].append([index, sequence, logical, logical + (2 if public else 0), logical + 5,
                                        publication, incarnation, digest, 0, 0, 0, 0])
            consumer_rows.append([index, sequence, logical, logical + 100, logical + 110,
                                  logical + 120 if ack else 0, publication, incarnation, digest,
                                  len(consumer_rows) + 1, 0, 0])
    for name, rows in producer_rows.items():
        raw_file(directory / (name + ".samples.bin"), rows)
    raw_file(directory / "consumer.samples.bin", consumer_rows)
    return request, case


class SourceStudyEvidence(unittest.TestCase):
    def test_segment_tuning_checks_smaller_segment_boundaries(self):
        options = argparse.Namespace(segments_kib=[52, 53], payload_bytes=1024, credits=32, rounds=1,
                                     offer_rate=0, cpus=None, messages=32, acknowledgment="none")
        parser = argparse.ArgumentParser()
        def reject(message):
            raise ValueError(message)

        with patch.object(parser, "error", side_effect=reject):
            with self.assertRaisesRegex(ValueError, "52 KiB"):
                tune_segment_size.planned_attempts(options, parser)
        options.messages = 96
        self.assertEqual(len(tune_segment_size.planned_attempts(options, parser)), 2)

    def test_queuefull_verification_requires_present_build_provenance(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            (root / "raw").mkdir()
            (root / "baseline" / "provenance").mkdir(parents=True)
            tier2_transport_ab.write_json(root / "manifest.json", dict(
                study=tier2_transport_ab.STUDY, format=tier2_transport_ab.FORMAT, attempts=[],
                dependency=tier2_transport_ab.ipc.pinned_dependency(), failures=[], finished_utc="done",
                raw_sha256={}, builds={"baseline": {"sha256": {"CMakeCache.txt": "missing", "executable": "raw"}}},
            ))
            with patch.object(tier2_transport_ab, "plan", return_value=[]):
                with self.assertRaisesRegex((RuntimeError, ValueError), "Build provenance file list differs"):
                    tier2_transport_ab.verify(root)

    def test_segment_tuning_replays_worker_options_in_the_original_order(self):
        # Source replay compares the executed argv with the retained case.
        # Saving the case in sorted JSON must not change that argv.
        options = argparse.Namespace(segments_kib=[4096, 256, 1024], payload_bytes=1024, credits=64,
                                     rounds=3, offer_rate=100000, cpus=None, messages=None,
                                     acknowledgment="none")
        attempts = tune_segment_size.planned_attempts(options, argparse.ArgumentParser())
        self.assertEqual(len(attempts), 9)
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "plan.json"
            study.write_json(path, attempts)
            restored = study.load_json(path.read_text())
        for original, saved in zip(attempts, restored):
            commands = [study.command("worker", "producer", case["request"]["profile"], case["case"],
                                      Path("/session"), Path("/samples")) for case in (original, saved)]
            self.assertEqual(commands[0], commands[1])

    def check_fixture(self, profile="rr-required", layout="distinct", mutate=None):
        with tempfile.TemporaryDirectory() as temporary:
            directory = Path(temporary)
            request, case = fixture(directory, profile, layout)
            if mutate:
                mutate(directory)
            return study.validate_attempt(directory, request, case, "0.5.2", DEPENDENCY)

    def test_all_profiles_and_producer_layouts_have_exact_coverage(self):
        for profile in study.PROFILES:
            for layout in study.LAYOUTS:
                with self.subTest(profile=profile, layout=layout):
                    report = self.check_fixture(profile, layout)
                    self.assertEqual((report["accepted"], report["delivered"], report["pending"]), (4, 4, 0))
                    self.assertEqual(report["acknowledgments"], 4 if profile.endswith("required") else 0)
                    self.assertEqual(report["per_input"][0]["delivery"]["p99_ns"], 100)
                    self.assertEqual(report["per_input"][1]["delivery"]["count"], 2)
                    self.assertAlmostEqual(report["completed_per_second"], 4e9 / 9000)

    def test_fair_skew_retains_exact_input_counts_and_first_half_service(self):
        for layout in study.LAYOUTS:
            for profile in study.FAIR_PROFILES:
                with self.subTest(layout=layout, profile=profile), tempfile.TemporaryDirectory() as temporary:
                    directory = Path(temporary)
                    request, case = fixture(directory, profile, layout, skew=4)
                    report = study.validate_attempt(directory, request, case, "0.5.2", DEPENDENCY)
                    self.assertEqual((report["accepted"], report["delivered"], report["pending"]), (3, 3, 0))
                    self.assertEqual(report["acknowledgments"], 3 if profile.endswith("required") else 0)
                    primary, secondary = report["per_input"]
                    self.assertEqual([primary["delivered"], secondary["delivered"]], [2, 1])
                    self.assertEqual([primary["first_half_service_share"], secondary["first_half_service_share"]], [1, 0])
                    self.assertAlmostEqual(report["completed_per_second"], 3e9 / 9000)

    def test_weighted_profiles_pin_the_seed_in_each_retained_actor(self):
        for profile in study.WEIGHTED_PROFILES:
            for seed in (0, (1 << 64) - 1):
                with self.subTest(profile=profile, seed=seed), tempfile.TemporaryDirectory() as temporary:
                    directory = Path(temporary)
                    request, case = fixture(directory, profile, skew=4, random_seed=seed)
                    report = study.validate_attempt(directory, request, case, "0.5.2", DEPENDENCY)
                    self.assertEqual(report["case_values"]["random_seed"], seed)
                    self.assertEqual(report["acknowledgments"], 3 if profile.endswith("required") else 0)
                    with self.assertRaisesRegex(ValueError, "Setup dimensions"):
                        study.validate_attempt(directory, request, dict(case, random_seed=1), "0.5.2", DEPENDENCY)

    def test_raw_corruption_is_rejected(self):
        def change(field, value):
            def mutate(directory):
                path = directory / "consumer.samples.bin"
                rows = [list(row) for row in study.read_samples(path)]
                rows[2][field] = value
                raw_file(path, rows)
            return mutate
        for field, value in ((0, 8), (1, 1), (2, 0), (3, 1), (5, 0), (6, 777), (7, 77), (8, 0), (9, 88), (11, 1)):
            with self.subTest(field=field), self.assertRaises(ValueError):
                self.check_fixture(mutate=change(field, value))
        def truncated(directory):
            path = directory / "consumer.samples.bin"
            path.write_bytes(path.read_bytes()[:-1])
        with self.assertRaises(ValueError):
            self.check_fixture(mutate=truncated)

    def test_original_stdout_commands_and_exit_codes_are_authoritative(self):
        def changed_stdout(directory):
            path = directory / "consumer.stdout.txt"
            path.write_text(path.read_text() + "{}\n")
        def changed_command(directory):
            path = directory / "producer-0.command.json"
            args = study.load_json(path.read_text())
            args[args.index("--profile") + 1] = "nanomsg"
            json_file(path, args)
        def changed_exit(directory):
            path = directory / "control.jsonl"
            rows = [study.load_json(line) for line in path.read_text().splitlines()]
            next(row for row in rows if row["kind"] == "exit")["returncode"] = 1
            path.write_text("".join(json.dumps(row) + "\n" for row in rows))
        def premature_finish(directory):
            path = directory / "control.jsonl"
            rows = [study.load_json(line) for line in path.read_text().splitlines()]
            finish = next(i for i, row in enumerate(rows) if row["kind"] == "command" and row["value"] == "FINISH")
            done = next(i for i, row in enumerate(rows) if row["kind"] == "event" and row["value"]["event"] == "DONE")
            command = rows.pop(finish)
            command["sent_ns"] = 10500
            rows.insert(done, command)
            path.write_text("".join(json.dumps(row) + "\n" for row in rows))
        for mutate in (changed_stdout, changed_command, changed_exit, premature_finish):
            with self.subTest(mutate=mutate.__name__), self.assertRaises(ValueError):
                self.check_fixture(mutate=mutate)

    def test_plan_retains_every_profile_in_each_rotation(self):
        cases, attempts = study.plan()
        self.assertEqual(len(cases), 8)
        self.assertEqual(len(attempts), 120)
        for case in cases:
            for round_index in (1, 2, 3):
                rows = [row for row in attempts if row["case"] == case and row["round"] == round_index]
                self.assertEqual({row["profile"] for row in rows}, set(study.PROFILES))
                self.assertEqual([row["position"] for row in rows], [1, 2, 3, 4, 5])
        for bad in (dict(inputs=[True]), dict(rotations=True), dict(messages=0), dict(warmup=-1),
                    dict(payload_bytes=65), dict(layouts=["distinct", "distinct"]), dict(ring_slots=0),
                    dict(skew=True), dict(skew=256), dict(profiles=[]), dict(profiles=["fair-required"] * 2),
                    dict(profiles=["weighted-required"]), dict(random_seed=-1),
                    dict(random_seed=True), dict(random_seed=1 << 64)):
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                study.plan(**bad)

        _, attempts = study.plan(inputs=[2], layouts=["distinct"], rotations=2,
                                 profiles=["fair-none", "nanomsg"], skew=4)
        self.assertEqual([row["profile"] for row in attempts], ["fair-none", "nanomsg", "nanomsg", "fair-none"])
        cases, attempts = study.plan(inputs=[2], layouts=["distinct"], rotations=1, profiles=study.WEIGHTED_PROFILES,
                                     skew=4, random_seed=0)
        self.assertEqual([row["profile"] for row in attempts], list(study.WEIGHTED_PROFILES))
        self.assertEqual(next(iter(cases.values()))["random_seed"], 0)

    def test_control_coordinator_handles_fresh_workers_and_rejects_extra_output(self):
        script = """import json, os, sys
for stage in ('READY', 'WARM', 'DONE'):
    print(json.dumps(dict(event=stage, pid=os.getpid())), flush=True)
    if stage != 'DONE':
        sys.stdin.readline()
if len(sys.argv) > 1:
    print('{}', flush=True)
sys.stdin.readline()
"""
        for extra in (False, True):
            with self.subTest(extra=extra), tempfile.TemporaryDirectory() as temporary:
                workers = study.Workers(Path(temporary), 5)
                try:
                    workers.start("consumer", [sys.executable, "-u", "-c", script, *(["extra"] if extra else [])])
                    workers.events({"consumer": "READY"})
                    workers.send(["consumer"], "PRELOAD")
                    workers.events({"consumer": "WARM"})
                    workers.send(["consumer"], "START 1")
                    workers.events({"consumer": "DONE"})
                    workers.send(["consumer"], "FINISH")
                    if extra:
                        with self.assertRaises(ValueError):
                            workers.exited()
                    else:
                        workers.exited()
                finally:
                    workers.close()

    def test_missing_or_unterminated_control_records_have_a_deadline(self):
        script = "import sys,time;sys.stdout.write('{');sys.stdout.flush();time.sleep(10)"
        with tempfile.TemporaryDirectory() as temporary:
            workers = study.Workers(Path(temporary), 0.1)
            try:
                workers.start("consumer", [sys.executable, "-u", "-c", script])
                with self.assertRaisesRegex(ValueError, "deadline"):
                    workers.events({"consumer": "READY"})
            finally:
                workers.close()

    def test_raw_archives_reject_paths_links_and_duplicate_members(self):
        for name, mode in (("../escape", "regular"), ("sample", "symlink"), ("sample", "duplicate")):
            with self.subTest(mode=mode), tempfile.TemporaryDirectory() as temporary:
                directory = Path(temporary)
                archive_path = directory / "raw.tar.gz"
                with tarfile.open(archive_path, "w:gz") as archive:
                    member = tarfile.TarInfo(name)
                    if mode == "symlink":
                        member.type, member.linkname = tarfile.SYMTYPE, "outside"
                        archive.addfile(member)
                    else:
                        member.size = 1
                        archive.addfile(member, io.BytesIO(b'x'))
                        if mode == "duplicate":
                            archive.addfile(member, io.BytesIO(b'y'))
                target = directory / "out"
                target.mkdir()
                with self.assertRaises(ValueError):
                    study.extract_attempt(archive_path, target)

    def test_archived_samples_reconstruct_reports_and_reject_a_changed_summary(self):
        with tempfile.TemporaryDirectory() as temporary:
            output = Path(temporary)
            (output / "raw").mkdir()
            (output / "provenance").mkdir()
            options = dict(inputs=[2], layouts=["distinct"], rotations=1, messages=2, warmup=1,
                           payload_bytes=64, ring_slots=8, budget_ms=60000)
            cases, attempts = study.plan(**options)
            source = dict(commit="0" * 40, version="0.5.2", sha256={})
            manifest = dict(format="angaria-source-selection-v1", complete=True, failures=[], source=source,
                            source_after=source, executable_sha256_before="1" * 64, executable_sha256_after="1" * 64,
                            build=dict(sha256={"executable": "1" * 64}), dependency=DEPENDENCY, plan_options=options,
                            cases=cases, attempts=attempts, raw_sha256={})
            reports = []
            for request in attempts:
                with tempfile.TemporaryDirectory() as raw:
                    directory = Path(raw)
                    _, case = fixture(directory, request["profile"])
                    reports.append(study.validate_attempt(directory, request, case, "0.5.2", DEPENDENCY))
                    name, digest = study.archive_attempt(directory, output, request["attempt"])
                    manifest["raw_sha256"][name] = digest
            json_file(output / "manifest.json", manifest)
            (output / "reports.jsonl").write_text("".join(json.dumps(row) + "\n" for row in reports))
            study.publish_summary(output, manifest, reports)
            checked_manifest, checked_reports = study.reconstruct(output)
            self.assertEqual(checked_reports, reports)
            study.publish_summary(output, checked_manifest, checked_reports, compare=True)
            summary_path = output / "summary.json"
            summary = study.load_json(summary_path.read_text())
            summary["rows"][0]["median"] = 0
            json_file(summary_path, summary)
            with self.assertRaisesRegex(ValueError, "Summary differs"):
                study.publish_summary(output, checked_manifest, checked_reports, compare=True)
            archive = output / next(iter(manifest["raw_sha256"]))
            archive.write_bytes(archive.read_bytes() + b"changed")
            with self.assertRaisesRegex(ValueError, "archive hash"):
                study.reconstruct(output)

    def test_nearest_rank_quantiles_do_not_invent_a_tail_estimate(self):
        result = study.quantiles(list(range(1, 101)))
        self.assertEqual((result["p50_ns"], result["p99_ns"]), (50, 99))
        self.assertNotIn("p999_ns", result)
        self.assertEqual(study.quantiles([0, 0])["p50_ns"], 0)


if __name__ == "__main__":
    unittest.main()
