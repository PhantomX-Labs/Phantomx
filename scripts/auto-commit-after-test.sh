#!/usr/bin/env bash
set -euo pipefail

# Local helper: build + test, then create a local git commit if tests pass.
# Safety: does NOT push. Commits only staged changes by default.

usage() {
  cat <<'USAGE'
Usage:
  scripts/auto-commit-after-test.sh [-m "English commit message"] [--all] [--dry-run] [--build-dir build] [--jobs N]

Options:
  -m, --message    Commit message. If omitted, an English summary is generated automatically from staged changes.
  --all            Stage all tracked/untracked changes with `git add -A` (use carefully)
  --dry-run        Run build and tests, generate/show commit message, but do not create a commit
  --build-dir      CMake build directory (default: build)
  --jobs           Parallel build jobs (default: nproc)
  -h, --help       Show this help

Behavior:
  1. Optionally stages changes.
  2. Generates an English commit summary/description if -m is not provided.
  3. Runs CMake build.
  4. Runs ctest --output-on-failure.
  5. If tests pass, creates a local commit (unless --dry-run).
  6. Never pushes.
USAGE
}

MESSAGE=""
STAGE_ALL=false
DRY_RUN=false
BUILD_DIR="build"
JOBS="$(nproc)"

while [[ $# -gt 0 ]]; do
  case "$1" in
    -m|--message)
      MESSAGE="${2:-}"
      shift 2
      ;;
    --all)
      STAGE_ALL=true
      shift
      ;;
    --dry-run)
      DRY_RUN=true
      shift
      ;;
    --build-dir)
      BUILD_DIR="${2:-}"
      shift 2
      ;;
    --jobs)
      JOBS="${2:-}"
      shift 2
      ;;
    -h|--help)
      usage
      exit 0
      ;;
    *)
      echo "Unknown argument: $1" >&2
      usage >&2
      exit 1
      ;;
  esac
done

if ! git rev-parse --is-inside-work-tree >/dev/null 2>&1; then
  echo "Error: not inside a git repository." >&2
  exit 1
fi

if [[ "$STAGE_ALL" == true ]]; then
  echo "Staging all changes (git add -A)..."
  git add -A
fi

if git diff --cached --quiet; then
  echo "No staged changes to commit. Stage files first, or use --all intentionally." >&2
  exit 1
fi

generate_message() {
  local files summary areas title body
  files="$(git diff --cached --name-only)"
  summary="$(git diff --cached --shortstat | sed 's/^ *//')"
  areas="$(printf '%s\n' "$files" | awk -F/ '{print $1}' | sort -u | paste -sd ', ' -)"

  if printf '%s\n' "$files" | grep -q '^src/'; then
    title="chore: update project changes"
  else
    title="chore: update repository files"
  fi

  if printf '%s\n' "$files" | grep -Eq '^src/|^include/|^apps/|^tests/|^CMakeLists.txt'; then
    title="feat: update implementation and tests"
  fi
  if printf '%s\n' "$files" | grep -Eq '^docs/|^README.md|^LICENSE'; then
    if printf '%s\n' "$files" | grep -Eq '^src/|^include/|^apps/|^tests/|^CMakeLists.txt'; then
      title="chore: update implementation and documentation"
    else
      title="docs: update documentation"
    fi
  fi

  body="Summary:
- Auto-generated commit after successful build and tests.
- Areas: ${areas:-repository}
- Changes: ${summary:-staged changes}

Files:
$(printf '%s\n' "$files" | sed 's/^/- /')"

  printf '%s\n\n%s\n' "$title" "$body"
}

if [[ -z "$MESSAGE" ]]; then
  MESSAGE="$(generate_message)"
fi

echo "==> Commit message"
echo "------------------------------------------------------------"
echo "$MESSAGE"
echo "------------------------------------------------------------"

echo "==> Building ($BUILD_DIR, jobs=$JOBS)"
cmake --build "$BUILD_DIR" -j"$JOBS"

echo "==> Testing"
ctest --test-dir "$BUILD_DIR" --output-on-failure

if [[ "$DRY_RUN" == true ]]; then
  echo "==> Dry run complete. Tests passed; no commit created."
  exit 0
fi

echo "==> Tests passed. Creating local commit (no push)..."
git commit -m "$MESSAGE"

echo "==> Commit created:"
git --no-pager log -1 --oneline
