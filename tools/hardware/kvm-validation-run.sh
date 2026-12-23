#!/bin/sh
# Nightly KVM validation (docs/hardware-testing.md): fetch origin/main into a
# worktree of its own and run make validate-kvm there. The checkout given as
# $1 (default ~/eidolon) is only fetched, never changed.
set -eu
repo=${1:-"$HOME/eidolon"}
work=${2:-"$HOME/eidolon-kvm"}
reports=${3:-"$HOME/eidolon-kvm-reports"}
git -C "$repo" fetch --quiet origin main
if [ ! -d "$work" ]; then
    git -C "$repo" worktree add --detach "$work" origin/main
else
    git -C "$work" checkout --quiet --detach origin/main
fi
mkdir -p "$reports"
cd "$work"
status=0
make validate-kvm OUT="$work/out-kvm" || status=$?
cp -r "$work/out-kvm/validation/." "$reports/" 2>/dev/null || true
exit "$status"
