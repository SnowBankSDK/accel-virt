#!/usr/bin/env bash
# Usage: apply_patch_series.sh <git checkout> <patch>...
# Leaves the checkout's files the patches touch as HEAD plus the series, in order,
# and touches nothing when they already are.
set -euo pipefail

apply_series() {
    local dir=$1 patches=("${@:2}") scratch files present expected current
    scratch=$(mktemp -d)
    files=$(for patch in "${patches[@]}"; do git -C "$dir" apply --numstat "$patch" | cut -f3; done | sort -u)
    GIT_INDEX_FILE="$scratch/expected" git -C "$dir" read-tree HEAD
    for patch in "${patches[@]}"; do GIT_INDEX_FILE="$scratch/expected" git -C "$dir" apply --cached "$patch"; done
    expected=$(GIT_INDEX_FILE="$scratch/expected" git -C "$dir" write-tree)
    GIT_INDEX_FILE="$scratch/current" git -C "$dir" read-tree HEAD
    present=$(for file in $files; do
        if [ -e "$dir/$file" ] || git -C "$dir" cat-file -e "HEAD:$file" 2>/dev/null; then echo "$file"; fi
    done)
    # shellcheck disable=SC2086
    GIT_INDEX_FILE="$scratch/current" git -C "$dir" add -- $present
    current=$(GIT_INDEX_FILE="$scratch/current" git -C "$dir" write-tree)
    rm -rf "$scratch"
    [ "$expected" = "$current" ] && return
    for file in $files; do
        if git -C "$dir" cat-file -e "HEAD:$file" 2>/dev/null; then
            git -C "$dir" checkout HEAD -- "$file"
        else
            rm -f "$dir/$file"
        fi
    done
    for patch in "${patches[@]}"; do git -C "$dir" apply "$patch"; done
}

apply_series "$@"
