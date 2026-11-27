#!/usr/bin/env bash
#
# Disable upstream Godot's heavy GitHub Actions workflows on the fork; .github/workflows/fork_ci.yml
# replaces them. The workflow files stay in the tree (so upstream merges stay conflict-free); they are only
# switched off in the fork's Actions settings, which gh can undo at any time.
#
# Usage:
#   misc/fork/disable_upstream_workflows.sh             # disable
#   misc/fork/disable_upstream_workflows.sh --enable    # undo: enable them again
#   misc/fork/disable_upstream_workflows.sh --dry-run   # print what would change
#
# Environment:
#   REPO  Repository (owner/name) to act on. Default: Himasnhu-AT/godot. Never godotengine/*.
#
# Requires gh, logged in with admin rights on REPO.

set -euo pipefail

REPO="${REPO:-Himasnhu-AT/godot}"

# runner.yml ("🔗 GHA") is the only one triggered by push and pull_request; it calls the others. Those
# are disabled too so they can't be started by hand by mistake. static_checks.yml stays enabled.
WORKFLOWS="runner.yml
linux_builds.yml
macos_builds.yml
windows_builds.yml
android_builds.yml
ios_builds.yml
visionos_builds.yml
web_builds.yml"

action="disable"
dry_run=0
for arg in "$@"; do
	case "$arg" in
	--enable) action="enable" ;;
	--dry-run) dry_run=1 ;;
	-h | --help)
		sed -n '2,15p' "$0"
		exit 0
		;;
	*)
		printf 'error: unknown argument %s\n' "$arg" >&2
		exit 1
		;;
	esac
done

if ! [[ "$REPO" =~ ^[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+$ ]]; then
	printf 'error: REPO must look like owner/name, got %s\n' "$REPO" >&2
	exit 1
fi
case "$(printf '%s' "$REPO" | tr '[:upper:]' '[:lower:]')" in
godotengine/*)
	printf 'error: REPO=%s: this script only ever targets the fork, never godotengine/*.\n' "$REPO" >&2
	exit 1
	;;
esac

# "<file> <state>" for every workflow, e.g. "runner.yml active" or "runner.yml disabled_manually".
states="$(gh workflow list --repo "$REPO" --all --limit 200 --json path,state \
	--jq '.[] | "\(.path | split("/") | last) \(.state)"')"

for wf in $WORKFLOWS; do
	state="$(printf '%s\n' "$states" | awk -v wf="$wf" '$1 == wf { print $2 }')"
	if [ -z "$state" ]; then
		printf '%-22s not found on %s, skipped\n' "$wf" "$REPO"
		continue
	fi
	if [ "$action" = "disable" ] && [ "$state" != "active" ]; then
		printf '%-22s already %s\n' "$wf" "$state"
		continue
	fi
	if [ "$action" = "enable" ] && [ "$state" = "active" ]; then
		printf '%-22s already active\n' "$wf"
		continue
	fi
	if [ "$dry_run" = 1 ]; then
		printf '%-22s would run: gh workflow %s %s --repo %s\n' "$wf" "$action" "$wf" "$REPO"
	else
		gh workflow "$action" "$wf" --repo "$REPO"
		printf '%-22s %sd\n' "$wf" "$action"
	fi
done
