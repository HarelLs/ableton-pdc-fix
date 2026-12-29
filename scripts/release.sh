#!/usr/bin/env bash
# The one way to release PDCFIX. See "Releasing" in AGENTS.md.
#
#   bash scripts/release.sh          check the release and run the tests; changes nothing on GitHub
#   bash scripts/release.sh --push   also archive the last release, push main, tag, and wait for the DRAFT release
#   bash scripts/release.sh --archive <git ref> <vX.Y.Z>   snapshot an old release into "deprecated versions/"
#
# It never publishes the draft release: the owner does that on GitHub.
set -euo pipefail
cd "$(dirname "$0")/.."

ARCHIVE="deprecated versions"

fail() { echo "release: $*" >&2; exit 1; }
step() { printf '\n== %s\n' "$*"; }

# archive <git ref> <vX.Y.Z>: the release exactly as committed, plus a row in the archive's table
archive() {
    local ref="$1" name="$2" out="$ARCHIVE/$2" paths summary
    [ -e "$out" ] && fail "$out already exists"
    paths=$(git ls-tree --name-only "$ref" | grep -E '^(LICENSE|NOTICE|README\.md|CHANGELOG\.md|VST3_Plugin|Remote_Script|scripts)$')
    mkdir -p "$out"
    # shellcheck disable=SC2086  # the names above never contain spaces
    git archive "$ref" -- $paths | tar -x -C "$out"
    summary=$(git log -1 --format=%s "$ref" | sed -E 's/^v[0-9.]+: *//; s/\|/\//g')
    printf '| **[`%s`](./%s/)** | %s | Run `./scripts/install_mac.sh` or `.\\scripts\\install_win.ps1` inside `%s/`. |\n' \
        "$name" "$name" "$summary" "$name" >> "$ARCHIVE/README.md"
    echo "archived $name"
}

# last_run <workflow file> <commit> <event>: id of the newest such run, 0 if there is none
last_run() {
    gh run list --workflow "$1" --commit "$2" --event "$3" -L 1 --json databaseId -q '.[0].databaseId // 0'
}

# wait_for <workflow file> <commit> <event> [id of the run before]: until the newer run has passed.
# GitHub lists a new run only after a few seconds, so an older one must not be mistaken for it.
wait_for() {
    local id=""
    for _ in $(seq 30); do
        id=$(last_run "$1" "$2" "$3")
        [ "$id" -gt "${4:-0}" ] && break
        id=""
        sleep 10
    done
    [ -n "$id" ] || fail "GitHub did not start $1 for $2"
    echo "waiting for $1 (run $id); GitHub's Mac machines can be queued for a while"
    gh run watch "$id" --exit-status --interval 60 >/dev/null || fail "$1 failed: gh run view $id --log-failed"
}

case "${1:-}" in
    --archive)
        [ $# -eq 3 ] || fail "usage: release.sh --archive <git ref> <vX.Y.Z>"
        archive "$2" "$3"
        exit 0 ;;
    ""|--push) ;;
    *) fail "unknown option $1" ;;
esac

VERSION=$(sed -nE 's/.*PDCFIXER_VERSION_STR +"([0-9.]+)".*/\1/p' VST3_Plugin/src/core/pdc_version.h)
TAG="v$VERSION"

step "Checking $TAG"
[ -n "$VERSION" ] || fail "no version in pdc_version.h"
grep -qE "^VERSION *= *\"${VERSION//./\\.}\"" Remote_Script/PDCFixer/constants.py ||
    fail "Remote_Script/PDCFixer/constants.py does not say $VERSION"
grep -m1 '^## v' CHANGELOG.md | grep -qE "^## v${VERSION//./\\.}( |$)" || fail "the top CHANGELOG.md entry is not $TAG"
sed -n 1p README.md | grep -qF "$TAG" || fail "the README.md title does not say $TAG"
[ "$(git branch --show-current)" = main ] || fail "release from main (merge develop into it first, see AGENTS.md)"
[ -z "$(git status --porcelain)" ] || fail "commit (or remove) your local changes first"
git fetch -q --tags origin main
git merge-base --is-ancestor origin/main HEAD || fail "main is behind GitHub: pull first"
git rev-parse -q --verify "refs/tags/$TAG" >/dev/null && fail "$TAG is already released: bump the version"

step "Building and testing"
cmake -S VST3_Plugin -B VST3_Plugin/build-mac >/dev/null
cmake --build VST3_Plugin/build-mac --target PDCFixer pdc_core_test pdc_null_test -j8 >/dev/null
ctest --test-dir VST3_Plugin/build-mac --output-on-failure

if [ "${1:-}" != --push ]; then
    step "$TAG is ready. To release it: bash scripts/release.sh --push"
    exit 0
fi

PREVIOUS=$(git tag -l 'v*' --sort=-v:refname | sed -n 1p)
if [ -n "$PREVIOUS" ] && [ ! -d "$ARCHIVE/$PREVIOUS" ]; then
    step "Archiving $PREVIOUS"
    archive "$PREVIOUS" "$PREVIOUS"
    git add -- "$ARCHIVE"
    git commit -q -m "Archive $PREVIOUS in deprecated versions/"
fi

step "Pushing main"
git push -q origin main
COMMIT=$(git rev-parse HEAD)
wait_for build.yml "$COMMIT" push

step "Trial build of both downloads (a tag is only pushed if this passes)"
BEFORE=$(last_run release.yml "$COMMIT" workflow_dispatch)
gh workflow run release.yml --ref main
wait_for release.yml "$COMMIT" workflow_dispatch "$BEFORE"

step "Tagging $TAG"
BEFORE=$(last_run release.yml "$COMMIT" push)
git tag -a "$TAG" -m "PDCFIX $TAG" "$COMMIT"
git push -q origin "$TAG"
wait_for release.yml "$COMMIT" push "$BEFORE"

step "Draft release ready (not published)"
gh release view "$TAG" --json url,isDraft,assets -q '.url, "draft: \(.isDraft)", (.assets[].name)'
