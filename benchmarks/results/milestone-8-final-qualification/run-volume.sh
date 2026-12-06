#!/usr/bin/env bash
set -euo pipefail
tests=$1
scratch=$(mktemp -d /tmp/angaria-m8-6-volume.XXXXXX)
mount_path="$scratch/mounted"
mkdir "$mount_path"
filter='--gtest_filter=DiskLimitedProducerLog.CapacityLimitedVolumePreservesPublicReceiveReplayAndRetry'
case "$(uname -s)" in
  Darwin)
    mounted=0
    clean()
    {
      if [ "$mounted" = 1 ]; then hdiutil detach "$mount_path"; fi
    }
    trap clean EXIT
    hdiutil create -size 64m -fs APFS -volname Angaria86Volume -type UDIF "$scratch/storage.dmg"
    hdiutil attach -nobrowse -noautoopen -mountpoint "$mount_path" "$scratch/storage.dmg"
    mounted=1
    df -h "$mount_path"
    env TMPDIR="$mount_path" ANGARIA_ISOLATED_DISK_TEST=1 "$tests" "$filter"
    clean
    mounted=0
    rm "$scratch/storage.dmg"
    rmdir "$mount_path" "$scratch"
    ;;
  Linux)
    unshare -Urnm bash -euo pipefail -c '
      test -d "$1"
      mount -t tmpfs -o size=12m,mode=0700 tmpfs "$1"
      df -h "$1"
      env TMPDIR="$1" ANGARIA_ISOLATED_DISK_TEST=1 "$2" "$3"
    ' angaria-volume "$mount_path" "$tests" "$filter"
    rmdir "$mount_path" "$scratch"
    ;;
  *) exit 2 ;;
esac
