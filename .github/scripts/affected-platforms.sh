#!/usr/bin/env bash
# Decides which apps CI has to build. Prints linux=, windows= and macos= (true or false).
#
# It compares HEAD with the newest ancestor whose CI run passed, not with the previous push.
# So a change whose run was cancelled or failed is still tested by the next push, even if
# that push only touches another platform.
#
# A push to main also builds an app when one of its caches is missing there: only main saves
# them, and every branch reads them. Without this, main would skip a merge that its branch
# already tested, and the caches would stay missing.
#
# Everything is built for a manual run, a release (tag), a file it doesn't recognise, or
# when no passing ancestor is found.
#
# Needs GH_TOKEN, GITHUB_REPOSITORY, GITHUB_EVENT_NAME and GITHUB_REF, and the full git
# history. LINUX_CACHES and WINDOWS_CACHES list how the needed cache keys start, separated by
# spaces. Set PASSED_COMMITS (one hash per line) and SAVED_CACHES (one key per line) to try it
# without the GitHub API.
set -euo pipefail

everything() {
  echo "Building every app: $1" >&2
  printf '%s=true\n' linux windows macos
  exit 0
}

[[ "${GITHUB_EVENT_NAME:-}" == workflow_dispatch ]] && everything "started by hand"
[[ "${GITHUB_REF:-}" == refs/tags/* ]] && everything "this is a release"

if [[ -z "${PASSED_COMMITS+set}" ]]; then
  PASSED_COMMITS=$(gh api --method GET "repos/$GITHUB_REPOSITORY/actions/workflows/ci.yml/runs" \
    -f event=push -f status=success -f per_page=100 --jq '.workflow_runs[].head_sha') ||
    everything "couldn't list earlier runs"
fi

base=""
while read -r commit; do
  if grep -qxF "$commit" <<<"$PASSED_COMMITS"; then base=$commit; break; fi
done < <(git rev-list HEAD)
[[ -n "$base" ]] || everything "no earlier commit has passed"

changed=$(git diff --name-only --no-renames "$base" HEAD)   # not inside the loop, so a failure stops the script

linux=false windows=false macos=false
while IFS= read -r file; do
  case "$file" in
    '' | *.md | LICENSE | licenses/* | logo.svg | .gitignore) ;;
    macos/*) macos=true ;;
    windows/*) windows=true ;;
    src/* | tests/* | data/* | packaging/* | CMakeLists.txt) linux=true ;;
    *) everything "$file may affect all of them" ;;
  esac
done <<<"$changed"

echo "Compared with $base, the newest commit that passed" >&2

if [[ "${GITHUB_REF:-}" == refs/heads/main ]]; then
  if [[ -z "${SAVED_CACHES+set}" ]]; then
    SAVED_CACHES=$(gh api --method GET "repos/$GITHUB_REPOSITORY/actions/caches" --paginate \
      -f ref=refs/heads/main -f per_page=100 --jq '.actions_caches[].key') ||
      everything "couldn't list main's caches"
  fi
  # True if a saved key starts with each of the given ones.
  all_saved() {
    local start key found
    for start in "$@"; do
      found=false
      while IFS= read -r key; do
        if [[ "$key" == "$start"* ]]; then found=true; break; fi
      done <<<"$SAVED_CACHES"
      if ! $found; then echo "main has no cache $start" >&2; return 1; fi
    done
  }
  # Not quoted: the lists are split at the spaces.
  all_saved ${LINUX_CACHES:-} || linux=true
  all_saved ${WINDOWS_CACHES:-} || windows=true
fi

printf 'linux=%s\nwindows=%s\nmacos=%s\n' "$linux" "$windows" "$macos"
