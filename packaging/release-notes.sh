#!/bin/sh
# Prints the CHANGELOG.md sections that the given earlier tag did not have yet,
# or all of them without a tag. Usage: packaging/release-notes.sh [v0.1.0]
set -eu
old=$(mktemp)
trap 'rm -f "$old"' EXIT
if [ -n "${1:-}" ]; then git show "$1:CHANGELOG.md" | grep '^## ' > "$old" || :; fi
awk -v old="$old" 'FILENAME == old { seen[$0]; next } /^## / { keep = !($0 in seen) } keep' "$old" CHANGELOG.md
