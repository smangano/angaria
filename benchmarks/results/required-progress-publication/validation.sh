#!/usr/bin/env bash
# Run after the uninstrumented timing cohort has finished on the host.
set -euo pipefail
pair=$1
out=$2
jobs=$3
build="$pair/build"
mkdir "$out"
cmake=$(cat "$pair/cmake-path")
"$cmake" --build "$build" --parallel "$jobs" --target angaria_tests angaria_admission_storage_tests angaria_recorded_admission_tests > "$out/build.log" 2>&1
cd "$build"
./angaria_tests '--gtest_filter=RecordedProgressTest.*:RecordedLossProgress.*:RecordedAcknowledgedQueueTest.*:RecordedMultiSourceRecovery.*:RecordedLossRecovery.*:*RecordedMultiSourceDeath*:*RecordedLossDeath*:*RecordedAcknowledgedDeath*' > "$out/progress.log" 2>&1
./angaria_admission_storage_tests '--gtest_filter=PublicRuntimeStorageTest.*' > "$out/storage.log" 2>&1
./angaria_recorded_admission_tests '--gtest_filter=RecordedAdmission.ReopeningAnAcknowledgedSourceUnderTheSameTaskDoesNotReuseTokens:RecordedAdmission.InterruptedAttachmentCanBeRecoveredAfterSkippedTaskIncarnations' > "$out/attachment.log" 2>&1
for suite in progress storage attachment; do
  grep -E '^\[  PASSED  \] [1-9][0-9]* tests?' "$out/$suite.log"
done
