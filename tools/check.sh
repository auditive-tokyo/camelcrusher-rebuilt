#!/usr/bin/env bash
# Local quality checks.
#   check  build and show compiler errors and warnings
#   lint   re-parse this project's own sources with extra warnings enabled
#   test   build and run the test suite
#   all    check, lint and test (default)
set -euo pipefail

repo_root="$(cd "$(dirname "$0")/.." && pwd)"
build_dir="${CAMELCRUSHER_BUILD_DIR:-$repo_root/build}"
action="${1:-all}"

# Extra warnings for lint. They are added on top of the normal compile flags,
# so lint needs no build directory of its own.
lint_flags=(
  -Wall -Wextra -Wpedantic
  -Wshadow -Wconversion -Wsign-conversion -Wtype-limits
)

configure() {
  if [[ ! -f "$build_dir/CMakeCache.txt" ]]; then
    cmake -S "$repo_root" -B "$build_dir" >/dev/null
  fi
}

run_check() {
  configure
  echo "== check: building $build_dir"
  local log status=0
  log="$(mktemp)"
  cmake --build "$build_dir" -j8 >"$log" 2>&1 || status=$?
  # Only files that were recompiled report warnings; run lint for all of them.
  grep -E "(error|warning):" "$log" \
    | grep -v "ld: warning: ignoring duplicate libraries" \
    | sed "s|$repo_root/||" | sort -u || true
  rm -f "$log"
  if [[ $status -ne 0 ]]; then
    echo "✗ build failed" >&2
    return "$status"
  fi
  echo "✓ build succeeded"
}

run_lint() {
  configure
  echo "== lint: ${lint_flags[*]}"
  python3 -I - "$repo_root" "$build_dir/compile_commands.json" "${lint_flags[@]}" <<'PY'
import collections, json, re, subprocess, sys
from concurrent.futures import ThreadPoolExecutor

root, database, flags = sys.argv[1], sys.argv[2], sys.argv[3:]
own = ("src/", "include/", "tests/")
skip = ("src/compat_vst2/sdk/",)

def is_own(path):
    rel = path[len(root) + 1:] if path.startswith(root + "/") else None
    return rel is not None and rel.startswith(own) and not rel.startswith(skip)

entries = {}
for entry in json.load(open(database)):
    if is_own(entry["file"]):
        entries.setdefault(entry["file"], entry)

def parse(entry):
    command = entry["command"] + " -fsyntax-only " + " ".join(flags)
    result = subprocess.run(command, shell=True, cwd=entry["directory"],
                            capture_output=True, text=True)
    return result.returncode, result.stderr

pattern = re.compile(r"^(/[^:]+):(\d+):(\d+): (warning|error): (.*)$")
findings, failed = set(), 0
with ThreadPoolExecutor(max_workers=8) as pool:
    for code, stderr in pool.map(parse, entries.values()):
        failed += code != 0
        for line in stderr.splitlines():
            match = pattern.match(line)
            if match and is_own(match.group(1)):
                path, row, col, kind, message = match.groups()
                findings.add((path[len(root) + 1:], int(row), int(col), kind, message))

for path, row, col, kind, message in sorted(findings):
    print(f"{path}:{row}:{col}: {kind}: {message}")

def category(finding):
    flag = re.search(r"\[(-W[^\],]+)", finding[4])
    return flag.group(1) if flag else finding[3]

counts = collections.Counter(category(f) for f in findings)
print(f"-- {len(entries)} files, {len(findings)} findings")
for name, count in counts.most_common():
    print(f"   {count:4d} {name}")
sys.exit(1 if findings or failed else 0)
PY
}

run_test() {
  configure
  echo "== test"
  cmake --build "$build_dir" -j8 >/dev/null
  ctest --test-dir "$build_dir" --output-on-failure
}

case "$action" in
  check) run_check ;;
  lint) run_lint ;;
  test) run_test ;;
  all)
    status=0
    run_check || status=$?
    run_lint || status=$?
    run_test || status=$?
    exit "$status"
    ;;
  *)
    echo "Usage: $0 [check|lint|test|all]" >&2
    exit 1
    ;;
esac
