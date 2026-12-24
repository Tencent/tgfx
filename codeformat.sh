#!/usr/bin/env bash
cd $(dirname $0)

CLANG_FORMAT="${HOME}/.local/bin/clang-format"
if [ ! -f "$CLANG_FORMAT" ]; then
  CLANG_FORMAT=$(which clang-format 2>/dev/null || true)
fi

if [[ $(uname) == 'Darwin' ]]; then
  clangformat=$($CLANG_FORMAT --version 2>/dev/null)
  if [[ $clangformat =~ "14." ]]; then
    echo "----$clangformat----"
  else
    MAC_REQUIRED_TOOLS="python3 pipx"
    for TOOL in ${MAC_REQUIRED_TOOLS[@]}; do
      if [ ! $(which $TOOL) ]; then
        if [ ! $(which brew) ]; then
          echo "Homebrew not found. Trying to install..."
          /bin/bash -c "$(curl -fsSL https://raw.githubusercontent.com/Homebrew/install/HEAD/install.sh)" ||
            exit 1
        fi
        echo "$TOOL not found. Trying to install..."
        brew install $TOOL || exit 1
      fi
    done
    echo "----install clang-format----"
    pipx install clang-format==14
    CLANG_FORMAT="${HOME}/.local/bin/clang-format"
  fi
fi

if [ -z "$CLANG_FORMAT" ] || [ ! -x "$CLANG_FORMAT" ]; then
  echo "clang-format not found; install clang-format 14 to run this check" >&2
  exit 1
fi

# The directories this check covers: the project's own sources.
#   - vendor/ and third_party/ are third-party trees, never formatted here.
#   - web/ (besides demo/src) and ohos/ need toolchains this repository cannot build locally, so
#     covering them would mean reformatting sources no local build can verify. They stay out until
#     someone can build them.
DIRS=(
  include
  src
  hello2d
  test/src
  test/shader_tool
  test/minimal
  tools
  qt/src
  ios/Hello2D
  mac/Hello2D
  linux/src
  win/src
  web/demo/src
  android/app/src
)

# --changed [base] narrows the scan to the sources this work touched relative to `base` (default:
# HEAD, so only uncommitted edits). It also reports only the violations the work ADDED: a file the
# tree already had violations in still fails a whole-file check, which is how a local run ends up
# reporting formatting nobody in this change wrote. CI keeps the full scan.
CHANGED_BASE=""
while [ $# -gt 0 ]; do
  case "$1" in
    --changed)
      CHANGED_BASE="HEAD"
      if [ $# -gt 1 ] && [ "${2#-}" = "$2" ]; then
        CHANGED_BASE="$2"
        shift
      fi
      shift
      ;;
    *)
      echo "unknown argument: $1" >&2
      echo "usage: $0 [--changed [base]]" >&2
      exit 1
      ;;
  esac
done

is_covered() {
  local path="$1"
  for dir in "${DIRS[@]}"; do
    case "$path" in
      "$dir"/*) return 0 ;;
    esac
  done
  return 1
}

append_source() {
  case "$1" in
    *.cpp|*.c|*.h|*.mm|*.m) files+=("$1") ;;
  esac
}

files=()
if [ -n "$CHANGED_BASE" ]; then
  # A base that does not resolve would silently widen the scan back to nothing; fail loudly instead.
  if ! git rev-parse --verify --quiet "$CHANGED_BASE" >/dev/null; then
    echo "cannot resolve '$CHANGED_BASE'; pass a commit, a tag or a branch" >&2
    exit 1
  fi
  MERGE_BASE=$(git merge-base "$CHANGED_BASE" HEAD 2>/dev/null || echo "$CHANGED_BASE")
  echo "----scan the sources changed since $MERGE_BASE----"
  # Both the committed range and the working tree, so an uncommitted edit is checked too.
  while IFS= read -r file; do
    [ -f "$file" ] || continue
    is_covered "$file" || continue
    append_source "$file"
  done < <(git diff --name-only "$MERGE_BASE" HEAD; git diff --name-only HEAD; git diff --cached --name-only)
  # A file touched by several of those lists must be handed to clang-format once. The dedupe goes
  # through a while-read loop because macOS ships bash 3.2, which has no mapfile.
  if [ ${#files[@]} -gt 0 ]; then
    deduped=()
    while IFS= read -r file; do
      deduped+=("$file")
    done < <(printf '%s\n' "${files[@]}" | sort -u)
    files=("${deduped[@]}")
  fi
else
  for dir in "${DIRS[@]}"; do
    if [ ! -d "$dir" ]; then
      continue
    fi
    while IFS= read -r file; do
      append_source "$file"
    done < <(find "$dir" -type f)
  done
fi

if [ ${#files[@]} -eq 0 ]; then
  if [ -n "$CHANGED_BASE" ]; then
    echo "----no covered source changed since $MERGE_BASE----"
    exit 0
  fi
  echo "No source files found to check" >&2
  exit 1
fi

# The comparison files live in a private directory: a fixed /tmp name is shared with every other
# user and every concurrent run, and a symlink planted there would make the `git show` redirect
# truncate someone else's file. The trap removes the directory on every exit path, including
# Ctrl-C.
CODEFORMAT_TMP=$(mktemp -d "${TMPDIR:-/tmp}/codeformat.XXXXXX")
trap 'rm -rf "$CODEFORMAT_TMP"' EXIT

# Counts the formatting hunks clang-format would change in one source text. $1 is the text to read
# and $2 the name clang-format must assume for it: a base version lands in a temporary file whose
# own name carries no language, so without $2 the base would be measured as a language clang-format
# does not recognise and would always count zero hunks.
count_hunks() {
  "$CLANG_FORMAT" --assume-filename="$2" <"$1" | diff "$1" - | grep -c '^[0-9]'
}

if [ -n "$CHANGED_BASE" ]; then
  echo "----begin to scan code format (${#files[@]} changed files)----"
  # Only a violation this work added fails: the same file at `base` is the reference, so a
  # pre-existing violation in a line nobody touched stays out of the verdict. A file this work
  # renamed has to be measured at its OLD path, or its whole history reads as new and every
  # violation it ever carried is blamed on the rename.
  # git diff -M reports a rename as "R<score><TAB>old<TAB>new"; the lookup below greps that list
  # rather than a bash associative array, which bash 3.2 on macOS does not have.
  git diff --name-status -M "$MERGE_BASE" HEAD | grep '^R' >"$CODEFORMAT_TMP/renames" || true
  added=()
  for file in "${files[@]}"; do
    current=$(count_hunks "$file" "$file")
    base_path=$(awk -F'\t' -v new="$file" '$3 == new { print $2; exit }' "$CODEFORMAT_TMP/renames")
    [ -n "$base_path" ] || base_path="$file"
    if git show "$MERGE_BASE:$base_path" >"$CODEFORMAT_TMP/base" 2>/dev/null; then
      base=$(count_hunks "$CODEFORMAT_TMP/base" "$file")
    else
      base=0  # a new file has no reference, so every hunk in it is this work's
    fi
    if [ "$current" -gt "$base" ]; then
      added+=("$file  ($base -> $current hunks)")
      "$CLANG_FORMAT" "$file" | diff "$file" - | head -n 20
    fi
  done
  if [ ${#added[@]} -eq 0 ]; then
    echo "----Complete the code format check-----"
    exit 0
  fi
  echo "----Failed to pass the code format check----"
  printf '%s\n' "${added[@]}"
  echo "----${#added[@]} file(s) gained violations; run: clang-format -i <file>...----"
  exit 1
fi

echo "----begin to scan code format (${#files[@]} files)----"
# The verdict comes from clang-format itself, not from the working tree's git state: a local run
# with uncommitted work and a clean CI checkout reach the same answer, and only real formatting
# violations fail the check.
report=$("$CLANG_FORMAT" --dry-run -Werror "${files[@]}" 2>&1)
status=$?
if [ $status -eq 0 ]; then
  echo "----Complete the code format check-----"
  exit 0
fi

# The whole report, not a truncated head: a cut-off list hides the violations that matter and makes
# a large failure look like a small one.
echo "$report"
echo "----Failed to pass the code format check----"
offenders=$(echo "$report" | grep -oE '^[^ :]+\.(cpp|h|mm|m|c):' | sort -u | wc -l | tr -d ' ')
echo "----$offenders file(s) need formatting; run: clang-format -i <file>...----"
# A check reports, it never rewrites: the verdict must describe the sources as committed, otherwise
# every local run reformats unrelated files and the same run both fixes and fails. Format the
# offenders by hand with: clang-format -i <file>...
exit 1
