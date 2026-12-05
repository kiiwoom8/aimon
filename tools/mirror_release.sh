#!/usr/bin/env bash
# mirror_release.sh - copies a release to the public kiiwoom8/aimon-releases (2026-12-03), so kiiwoom8/aimon can go
# private: the PC, the phone and the web page fetch from aimon-releases first (common.h AIMON_RELEASE_BASES,
# Updater.java / AimonPacks.java BASES, web.html RAWS) and fall back to kiiwoom8/aimon.
#
#   mirror_release.sh release <tag> <title> <latest:true|false> <file>...   the release <tag>, its files replaced
#   mirror_release.sh pictures                                              the web page's pet pictures, into git
#
# Needs RELEASES_TOKEN: a fine-grained token for kiiwoom8/aimon-releases only, Contents read and write (Actions
# secret of kiiwoom8/aimon). Without it the mirror is skipped with a warning; with it, any failure fails the step.
set -euo pipefail

REPO=kiiwoom8/aimon-releases
if [ -z "${RELEASES_TOKEN:-}" ]; then
  echo "::warning::RELEASES_TOKEN is not set: nothing mirrored to $REPO (README, Releases and the public mirror)"
  exit 0
fi
export GH_TOKEN="$RELEASES_TOKEN"

case "${1:-}" in
release)
  tag=$2 title=$3 latest=$4
  shift 4
  notes="Mirror of kiiwoom8/aimon ${GITHUB_SHA:-}: Aimon downloads and self-updates read this release."
  # The stamp (*.sha256) is what a PC reads first: it goes up after every file it names (2026-12-06: a PC that read the
  # new stamp a second before Aimon.exe was replaced got "GitHub answered 404"; gh uploads files in no fixed order).
  files=() stamps=()
  for f in "$@"; do
    case "$f" in *.sha256) stamps+=("$f");; *) files+=("$f");; esac
  done
  if gh release view "$tag" -R "$REPO" >/dev/null 2>&1; then
    gh release upload "$tag" "${files[@]}" -R "$REPO" --clobber
    gh release edit "$tag" -R "$REPO" --title "$title" --notes "$notes" --latest="$latest"
  else
    gh release create "$tag" "${files[@]}" -R "$REPO" --title "$title" --notes "$notes" --latest="$latest"
  fi
  if [ "${#stamps[@]}" -gt 0 ]; then
    gh release upload "$tag" "${stamps[@]}" -R "$REPO" --clobber
  fi
  gh release view "$tag" -R "$REPO" --json assets --jq '.assets[].name'
  ;;
pictures)
  # web.html petUrls: species/<line>/art/<form>/hubs/sit@4x.png and reference@4x.png on main
  dir=$(mktemp -d)
  git clone -q --depth 1 "https://x-access-token:${RELEASES_TOKEN}@github.com/$REPO.git" "$dir"
  shopt -s nullglob
  for f in assets/species/*/art/*/hubs/sit@4x.png assets/species/*/art/*/reference@4x.png; do
    case "$f" in */_template/*) continue;; esac
    to="$dir/species/${f#assets/species/}"
    mkdir -p "$(dirname "$to")"
    cp "$f" "$to"
  done
  cd "$dir"
  git add -A species
  if git diff --cached --quiet; then
    echo "pictures: no change"
    exit 0
  fi
  git -c user.name="github-actions[bot]" -c user.email="41898282+github-actions[bot]@users.noreply.github.com" \
    commit -q -m "Pet pictures from kiiwoom8/aimon ${GITHUB_SHA:-}"
  for try in 1 2 3; do
    git push -q origin HEAD:main && { echo "pictures: pushed"; exit 0; }
    git pull -q --rebase origin main
  done
  exit 1
  ;;
*)
  echo "usage: $0 release <tag> <title> <latest> <file>... | pictures" >&2
  exit 2
  ;;
esac
