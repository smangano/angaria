"""Compare linked instruction spans of selected functions in the two original ARM64 Mac workers."""
import argparse
from collections import Counter
import hashlib
import json
from pathlib import Path
import re
import subprocess

# Match principal text symbols. llvm-nm also lists compiler-generated cold fragments.
NAMES = {
    "fixed_produce_stage": "void (anonymous namespace)::produce_stage<false, false>(",
    "fixed_consume_stage": "void (anonymous namespace)::consume_stage<false, false>(",
    "writer_send": "angaria::QueueWriter::send(angaria::PublicationId, angaria::MessageView, std::__1::span<angaria::DestinationOutcome",
    "producer_try_send": "angaria::detail::recorded::RecordedProducer::try_send(",
    "source_receive": "angaria::SourceQueueSet::receive(std::__1::chrono::duration<long long, std::__1::ratio<1l, 1000000000l>>)",
    "runtime_receive": "angaria::detail::runtime_receive_source(",
    "source_probe": "angaria::detail::recorded::RecordedSource::probe(",
    "source_choose": "angaria::detail::recorded::RecordedSource::State::choose(",
    "source_complete_none": "angaria::detail::recorded::RecordedSource::State::complete_none(",
    "bound_message": "angaria::detail::recorded::(anonymous namespace)::bound_message(",
    "decode_reference": "angaria::detail::recorded::(anonymous namespace)::decode_reference(",
    "progress_publish": "angaria::detail::recorded::ProgressStore::State::publish(",
}


def read_spans(binary, nm, objdump):
    text = subprocess.check_output([nm, "-n", "--defined-only", "--demangle", str(binary)], text=True)
    symbols = [(int(address, 16), name) for address, name in
               re.findall(r"^([0-9a-f]+) [tT] (.*)$", text, re.M)]
    spans = {}
    for key, prefix in NAMES.items():
        candidates = [(address, name) for address, name in symbols if name.startswith(prefix) and name.endswith(")") and " (.cold." not in name]
        if len(candidates) != 1:
            raise ValueError(f"Ambiguous {key} symbol: {candidates}")
        start, name = candidates[0]
        end = next(address for address, _ in symbols if address > start)
        output = subprocess.check_output(
            [objdump, "--demangle", "-d", "--start-address=" + hex(start), "--stop-address=" + hex(end),
             str(binary)], text=True)
        rows = re.findall(r"^[ \t]*([a-f0-9]+):[ \t]+([a-f0-9]{8})[ \t]+(\S+)[ \t]*(.*)$", output, re.M)
        if [int(addr, 16) for addr, *_ in rows] != list(range(start, end, 4)):
            raise ValueError("Incomplete ARM64 symbol span: " + key)
        spans[key] = dict(start=start, words=[bits for _, bits, _, _ in rows],
                          instructions=[(op, args) for _, _, op, args in rows])
    return spans


def summarize(baseline, candidate, nm, objdump):
    a, b = (read_spans(path, nm, objdump) for path in [baseline, candidate])
    result = dict(scope="Each span begins at the principal text symbol and ends at the next distinct text "
                        "symbol, including any trailing alignment. Counts describe linked machine instructions.",
                  binaries={label: hashlib.sha256(path.read_bytes()).hexdigest()
                            for label, path in (("baseline", baseline), ("candidate", candidate))}, symbols={})
    for key in NAMES:
        x, y = a[key], b[key]
        rec = dict(stock_unslid_address=hex(x["start"]), candidate_unslid_address=hex(y["start"]),
                   address_delta_bytes=y["start"] - x["start"],
                   stock_instruction_words=len(x["words"]), candidate_instruction_words=len(y["words"]),
                   identical_instruction_bytes=x["words"] == y["words"])
        if len(x["words"]) == len(y["words"]):
            diff = [i for i, (left, right) in enumerate(zip(x["words"], y["words"])) if left != right]
            rec["words_changed"] = len(diff)
            # LLVM adds a nearest symbol after absolute branch and ADRP targets.
            # Compare register operands independently of a missing or explicit load offset.
            def operand_shape(instruction):
                op, args = instruction
                args = args.split(" <", 1)[0]
                return op, re.findall(r"\b(?:[wxsdqvhb]\d+|sp|wsp|xzr|wzr|fp|lr)\b", args)

            rec["changed_opcode_or_register_layout"] = sum(
                operand_shape(x["instructions"][i]) != operand_shape(y["instructions"][i]) for i in diff)

            op_pairs = Counter((x["instructions"][i][0], y["instructions"][i][0]) for i in diff)
            rec["changed_opcode_pairs"] = {f"{left}/{right}": n for (left, right), n in sorted(op_pairs.items())}
            branches = [i for i in diff if x["instructions"][i][0] == y["instructions"][i][0] and
                        x["instructions"][i][0] in ("bl", "b")]
            same_target = 0
            for i in branches:
                first, second = (arm["instructions"][i][1] for arm in (x, y))
                if "<" in first and first.split("<", 1)[1] == second.split("<", 1)[-1]:
                    same_target += 1
            rec["changed_b_or_bl_same_symbolic_target"] = same_target
        result["symbols"][key] = rec
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("baseline", type=Path)
    parser.add_argument("candidate", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--nm", default="llvm-nm")
    parser.add_argument("--objdump", default="llvm-objdump")
    args = parser.parse_args()
    args.output.write_text(json.dumps(summarize(args.baseline, args.candidate, args.nm, args.objdump),
                                      indent=2, sort_keys=True) + "\n")
