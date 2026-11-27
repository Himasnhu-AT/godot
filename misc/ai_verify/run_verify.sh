#!/usr/bin/env bash
# Run an --ai-verify probe against a Godot project and print the verdict.
#
#   GODOT_BIN=/path/to/godot misc/ai_verify/run_verify.sh --project /path/to/game probe.gd
#   misc/ai_verify/run_verify.sh --project /path/to/game --reimport probe.gd
#
# Options and environment:
#   --project DIR        project folder (default: PROJECT_DIR, else the current folder)
#   --reimport           rebuild the project's .godot/ caches first (headless --import)
#   probe.gd             probe script (default: misc/ai_verify/example_probe.gd next to this file)
#   GODOT_BIN            engine binary with the ai_assistant module (SUMMER_BIN is accepted too)
#   OUT                  output folder (default: <project>/.godot/ai_verify/out)
#   MAX_SECONDS          probe budget (default 40); the engine ends the run 10 s after it
#   IMPORT_MAX_SECONDS   import budget (default 300)
#
# The game runs with a real renderer in an off-screen window that never takes focus or captures the mouse, with
# silent audio and user:// isolated under OUT. Exit code: 0 when the probe finished, no configured waypoint was
# missed and the engine logged no ERROR / SCRIPT ERROR / SHADER ERROR. WARNINGs are printed, not failed.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_DIR="${PROJECT_DIR:-$PWD}"
PROBE="$SCRIPT_DIR/example_probe.gd"
REIMPORT=0
while [[ $# -gt 0 ]]; do
  case "$1" in
    --project) PROJECT_DIR="$2"; shift 2 ;;
    --project=*) PROJECT_DIR="${1#--project=}"; shift ;;
    --reimport) REIMPORT=1; shift ;;
    -h|--help) sed -n '2,20p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'; exit 0 ;;
    *) PROBE="$1"; shift ;;
  esac
done
PROJECT_DIR="$(cd "$PROJECT_DIR" && pwd)"
if [[ ! -f "$PROJECT_DIR/project.godot" ]]; then
  echo "No project.godot in $PROJECT_DIR (use --project DIR)." >&2
  exit 1
fi
if [[ "$PROBE" != res://* ]]; then
  PROBE="$(cd "$(dirname "$PROBE")" && pwd)/$(basename "$PROBE")"
fi
OUT="${OUT:-$PROJECT_DIR/.godot/ai_verify/out}"
MAX_SECONDS="${MAX_SECONDS:-40}"
IMPORT_MAX_SECONDS="${IMPORT_MAX_SECONDS:-300}"

ENGINE="${GODOT_BIN:-${SUMMER_BIN:-}}"
if [[ -z "$ENGINE" ]]; then
  ENGINE="$(command -v godot || true)"
fi
if [[ -z "$ENGINE" || ! -x "$ENGINE" ]]; then
  echo "Set GODOT_BIN to an engine binary built with the ai_assistant module (an editor build)." >&2
  exit 1
fi

rm -rf "$OUT"
mkdir -p "$OUT"

# Import pre-pass: a never-opened checkout has no .godot/ caches, and the game would boot into "Unable to open file"
# and "invalid UID" errors that are not bugs. Headless on purpose: importing needs no pixels.
CLASS_CACHE="$PROJECT_DIR/.godot/global_script_class_cache.cfg"
if [[ "$REIMPORT" == 1 || ! -f "$CLASS_CACHE" ]]; then
  echo "Importing assets ..."
  import_started=$SECONDS
  "$ENGINE" --headless --import --disable-crash-handler --path "$PROJECT_DIR" >"$OUT/import.log" 2>&1 &
  import_pid=$!
  import_timed_out=0
  while kill -0 "$import_pid" 2>/dev/null; do
    if (( SECONDS - import_started >= IMPORT_MAX_SECONDS )); then
      kill "$import_pid" 2>/dev/null || true
      sleep 2
      kill -9 "$import_pid" 2>/dev/null || true
      import_timed_out=1
      break
    fi
    sleep 1
  done
  import_rc=0
  wait "$import_pid" || import_rc=$?
  if [[ "$import_timed_out" == 1 ]]; then
    echo "FAILED: asset import did not finish within ${IMPORT_MAX_SECONDS}s (raise IMPORT_MAX_SECONDS). Log: $OUT/import.log" >&2
    exit 1
  fi
  if [[ ! -f "$CLASS_CACHE" ]]; then
    echo "FAILED: asset import exited $import_rc without building .godot/. Log: $OUT/import.log" >&2
    tail -20 "$OUT/import.log" >&2
    exit 1
  fi
  echo "Imported in $((SECONDS - import_started))s (exit ${import_rc})."
fi

# The verify run. Never --headless: there would be no renderer and no frames. The engine ends the run by itself
# MAX_SECONDS + 10 s after the first frame, and kills a process whose main thread stops responding 20 s later.
"$ENGINE" \
  --disable-crash-handler \
  --path "$PROJECT_DIR" \
  --ai-verify "$PROBE" \
  --ai-verify-out "$OUT" \
  --ai-verify-max "$MAX_SECONDS" \
  >"$OUT/engine.log" 2>&1 || true

if [[ ! -f "$OUT/results.json" ]]; then
  echo "No results.json: the run never started. Engine output:" >&2
  tail -30 "$OUT/engine.log" >&2
  exit 1
fi

cat "$OUT/results.json"
echo
echo "Frames and full log: $OUT"

# Verdict. errors_seen lines are LEVEL|file:line|function|code|rationale; only WARNING is not a failure.
if command -v python3 >/dev/null 2>&1; then
  python3 - "$OUT/results.json" <<'PY'
import json, sys
d = json.load(open(sys.argv[1]))
reports = d.get("reports", {})
errors, warnings = [], []
for line in d.get("errors_seen", []):
    (warnings if line.split("|", 1)[0] == "WARNING" else errors).append(line)

def show(lines, limit=10):
    for l in lines[:limit]:
        print(f"  {l}", file=sys.stderr)
    if len(lines) > limit:
        print(f"  ... {len(lines) - limit} more in results.json", file=sys.stderr)

if warnings:
    print(f"WARNINGS: {len(warnings)} engine warning(s) during the run (not failures):", file=sys.stderr)
    show(warnings)
if not d.get("finished", False):
    why = "the engine ended it" if reports.get("_engine_timeout") else "it ran out of time or did not start"
    print(f"FAILED: probe did not finish ({why})", file=sys.stderr)
    show(errors)
    sys.exit(1)
if errors:
    print(f"FAILED: {len(errors)} engine error(s) during the run:", file=sys.stderr)
    show(errors)
    sys.exit(1)
if reports.get("error"):
    print(f"FAILED: {reports['error']}", file=sys.stderr)
    sys.exit(1)
missed = [k for k, v in reports.items() if k.endswith("_reached") and v is False]
if missed:
    print(f"FAILED: waypoints not reached: {', '.join(sorted(missed))}", file=sys.stderr)
    sys.exit(1)
print(f"PASSED: {len(d.get('frames', []))} frame(s), 0 errors, {len(warnings)} warning(s)")
PY
else
  echo "python3 not found: using a coarse reading of results.json"
  n_err=$(grep -cE '^[[:space:]]*"(ERROR|SCRIPT ERROR|SHADER ERROR)\|' "$OUT/results.json" || true)
  if ! grep -qE '^[[:space:]]*"finished": true' "$OUT/results.json"; then
    echo "FAILED: probe did not finish" >&2
    exit 1
  fi
  if (( n_err > 0 )); then
    echo "FAILED: ${n_err} engine error(s) during the run" >&2
    exit 1
  fi
  if grep -qE '_reached": false' "$OUT/results.json"; then
    echo "FAILED: waypoints not reached" >&2
    exit 1
  fi
  echo "PASSED"
fi
