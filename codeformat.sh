#!/usr/bin/env bash
cd "$(dirname "$0")" || exit 1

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
  test/shader_program_tool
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

merge_base=""
# Compare the working tree (including staged edits) with the merge base in one pass.
if [ "${1:-}" = --changed ] && [ "$#" -le 2 ]; then
  base=${2:-HEAD}
  merge_base=$(git merge-base "$base" HEAD) || exit 1
  tmp=$(mktemp -d "${TMPDIR:-/tmp}/codeformat.XXXXXX") || exit 1
  trap 'rm -rf "$tmp"' EXIT
  git diff --name-status -z -M --diff-filter=ACMRT "$merge_base" >"$tmp/changes" || exit 1
elif [ "$#" -gt 0 ]; then
  echo "usage: $0 [--changed [base]]" >&2
  exit 1
fi

files=()
base_paths=()
append_source() {
  case "$1" in
    *.cpp|*.c|*.h|*.mm|*.m|*.glsl) files+=("$1"); base_paths+=("$2") ;;
  esac
}

if [ -n "${merge_base:-}" ]; then
  # A rename carries two NUL-terminated paths. Compare with the original path even across directories.
  while IFS= read -r -d '' status && IFS= read -r -d '' file; do
    old="$file"
    case "$status" in
      R*|C*) IFS= read -r -d '' file ;;
    esac
    [ -f "$file" ] || continue
    for dir in "${DIRS[@]}"; do
      case "$file" in
        "$dir"/*) append_source "$file" "$old"; break ;;
      esac
    done
  done <"$tmp/changes"
  if [ ${#files[@]} -eq 0 ]; then
    echo "----no covered source changed since $merge_base----"
    exit 0
  fi
else
  for dir in "${DIRS[@]}"; do
    [ -d "$dir" ] || continue
    while IFS= read -r -d '' file; do
      append_source "$file" ""
    done < <(find "$dir" -type f -print0)
  done
  if [ ${#files[@]} -eq 0 ]; then
    echo "No source files found to check" >&2
    exit 1
  fi
fi

echo "----begin to scan code format (${#files[@]} files)----"
if report=$("$CLANG_FORMAT" --dry-run -Werror "${files[@]}" 2>&1); then
  echo "----Complete the code format check-----"
  exit 0
fi
if [ -z "${merge_base:-}" ]; then
  echo "$report" >&2
  exit 1
fi

# Only compare historical hunks when the batch check found violations.
count_hunks() {
  "$CLANG_FORMAT" --assume-filename="$2" <"$1" >"$tmp/formatted" || return 1
  diff "$1" "$tmp/formatted" >"$tmp/diff" || [ "$?" -eq 1 ] || return 1
  awk '/^[0-9]/ {n++} END {print n+0}' "$tmp/diff"
}

failed=0
for i in "${!files[@]}"; do
  file=${files[i]}
  current=$(count_hunks "$file" "$file") || exit 1
  [ "$current" -gt 0 ] || continue
  previous=0
  if git show "$merge_base:${base_paths[i]}" >"$tmp/base" 2>/dev/null; then
    previous=$(count_hunks "$tmp/base" "$file") || exit 1
  fi
  if [ "$current" -gt "$previous" ]; then
    echo "$file  ($previous -> $current hunks)"
    failed=1
  fi
done
exit "$failed"
