#!/usr/bin/env bash
#
# Merge the latest upstream Godot (godotengine/godot, branch master) into this fork.
#
# Run by .github/workflows/fork_upstream_sync.yml every day. It can also be run locally from a clean
# checkout; DRY_RUN=1 does the merge in a temporary branch and reports, without pushing or calling gh:
#
#   DRY_RUN=1 misc/fork/sync_upstream.sh
#
# Steps:
#   1. Fetch upstream master (remote "upstream", fetch only: its push URL is set to DISABLED).
#   2. Stop if upstream master is already merged into origin/master, or if a sync branch for the same
#      upstream commit already exists on origin (set FORCE=1 to sync anyway).
#   3. Create sync/upstream-<YYYYMMDD>-<shortsha> from origin/master and merge upstream with --no-ff.
#   4. On conflict: abort the merge and open (or update) one issue in $REPO that lists the conflicting files.
#   5. On success: update .github/UPSTREAM_PIN, commit, push the branch and open a PR against master in $REPO.
#      Sync PRs from older runs that are still open are closed with a comment pointing to the new one.
#
# Every gh call passes --repo "$REPO" explicitly, and the script refuses to run with REPO=godotengine/*:
# nothing it does can open a PR or an issue on upstream Godot.
#
# Environment:
#   REPO             Repository (owner/name) for issues and PRs. Default: Himasnhu-AT/godot.
#   DRY_RUN          1 = merge locally and report only; no push, no gh calls. Default: 0.
#   FORCE            1 = sync even if a sync branch for this upstream commit already exists, and
#                    overwrite that branch. Default: 0.
#   BASE_BRANCH      Fork branch to merge into. Default: master.
#   UPSTREAM_URL     Default: https://github.com/godotengine/godot.git
#   UPSTREAM_BRANCH  Default: master.
#   ORIGIN_REMOTE    Default: origin.
#   UPSTREAM_REMOTE  Default: upstream.
#   PIN_FILE         Default: .github/UPSTREAM_PIN
#   RUN_URL          Link to the CI run, added to issue and PR bodies (set by the workflow).
#   GH_TOKEN         Token used by gh (set by the workflow; locally gh uses your login).

set -euo pipefail

REPO="${REPO:-Himasnhu-AT/godot}"
DRY_RUN="${DRY_RUN:-0}"
FORCE="${FORCE:-0}"
BASE_BRANCH="${BASE_BRANCH:-master}"
UPSTREAM_URL="${UPSTREAM_URL:-https://github.com/godotengine/godot.git}"
UPSTREAM_BRANCH="${UPSTREAM_BRANCH:-master}"
ORIGIN_REMOTE="${ORIGIN_REMOTE:-origin}"
UPSTREAM_REMOTE="${UPSTREAM_REMOTE:-upstream}"
PIN_FILE="${PIN_FILE:-.github/UPSTREAM_PIN}"
RUN_URL="${RUN_URL:-}"

CONFLICT_ISSUE_TITLE="Upstream sync blocked: merge conflicts with godotengine/godot master"
SYNC_BRANCH_PREFIX="sync/upstream-"

log() {
	printf '%s\n' "$*"
}

warn() {
	if [ -n "${GITHUB_ACTIONS:-}" ]; then
		printf '::warning::%s\n' "$*"
	else
		printf 'warning: %s\n' "$*" >&2
	fi
}

die() {
	if [ -n "${GITHUB_ACTIONS:-}" ]; then
		printf '::error::%s\n' "$*"
	else
		printf 'error: %s\n' "$*" >&2
	fi
	exit 1
}

summary() {
	if [ -n "${GITHUB_STEP_SUMMARY:-}" ]; then
		printf '%s\n' "$*" >>"$GITHUB_STEP_SUMMARY"
	fi
}

is_true() {
	case "$1" in
	1 | true | yes) return 0 ;;
	*) return 1 ;;
	esac
}

is_dry_run() {
	is_true "$DRY_RUN"
}

# Prints the value of key $2 in the pin file as of commit $1, or nothing.
read_pin_key() {
	git show "$1:$PIN_FILE" 2>/dev/null | sed -n "s/^$2=//p" | sed -n '1p'
}

# Sets commit=$1 and date=$2 in the pin file, keeping its other lines (comments, repository, branch).
write_pin() {
	local sha="$1" day="$2" tmp
	tmp="$(mktemp)"
	if [ -f "$PIN_FILE" ]; then
		awk -v sha="$sha" -v day="$day" '
			/^commit=/ { print "commit=" sha; c = 1; next }
			/^date=/ { print "date=" day; d = 1; next }
			{ print }
			END {
				if (!c) print "commit=" sha
				if (!d) print "date=" day
			}
		' "$PIN_FILE" >"$tmp"
	else
		mkdir -p "$(dirname "$PIN_FILE")"
		{
			printf '# Upstream commit this fork is based on. Updated by .github/workflows/fork_upstream_sync.yml.\n'
			printf 'repository=%s\n' "${UPSTREAM_URL%.git}"
			printf 'branch=%s\n' "$UPSTREAM_BRANCH"
			printf 'commit=%s\n' "$sha"
			printf 'date=%s\n' "$day"
		} >"$tmp"
	fi
	cat "$tmp" >"$PIN_FILE"
	rm -f "$tmp"
}

# Prints the number of the open issue titled $CONFLICT_ISSUE_TITLE in $REPO, or nothing.
find_conflict_issue() {
	gh issue list --repo "$REPO" --state open --limit 200 --json number,title \
		--jq ".[] | select(.title == \"$CONFLICT_ISSUE_TITLE\") | .number" | sed -n '1p'
}

# --- Checks -------------------------------------------------------------------------------------------

if ! [[ "$REPO" =~ ^[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+$ ]]; then
	die "REPO must look like owner/name, got '$REPO'."
fi
repo_lc="$(printf '%s' "$REPO" | tr '[:upper:]' '[:lower:]')"
case "$repo_lc" in
godotengine/*) die "REPO=$REPO: this script only ever targets the fork, never godotengine/*." ;;
esac

cd "$(git rev-parse --show-toplevel)"

if ! git diff --quiet || ! git diff --cached --quiet; then
	die "The working tree has uncommitted changes; commit or stash them first."
fi
if ! git config user.email >/dev/null || ! git config user.name >/dev/null; then
	die "Set git user.name and user.email first."
fi
if ! is_dry_run && ! command -v gh >/dev/null; then
	die "gh (GitHub CLI) is required unless DRY_RUN=1."
fi

# --- Fetch --------------------------------------------------------------------------------------------

if current_url="$(git remote get-url "$UPSTREAM_REMOTE" 2>/dev/null)"; then
	if [ "${current_url%.git}" != "${UPSTREAM_URL%.git}" ]; then
		die "Remote '$UPSTREAM_REMOTE' points to $current_url, expected $UPSTREAM_URL."
	fi
else
	git remote add "$UPSTREAM_REMOTE" "$UPSTREAM_URL"
fi
# Fetch only: nothing may ever be pushed to upstream.
git remote set-url --push "$UPSTREAM_REMOTE" DISABLED

log "Fetching $ORIGIN_REMOTE/$BASE_BRANCH and $UPSTREAM_REMOTE/$UPSTREAM_BRANCH..."
git fetch --no-tags "$ORIGIN_REMOTE" "+refs/heads/$BASE_BRANCH:refs/remotes/$ORIGIN_REMOTE/$BASE_BRANCH"
git fetch --no-tags "$UPSTREAM_REMOTE" "+refs/heads/$UPSTREAM_BRANCH:refs/remotes/$UPSTREAM_REMOTE/$UPSTREAM_BRANCH"

base_sha="$(git rev-parse --verify "refs/remotes/$ORIGIN_REMOTE/$BASE_BRANCH^{commit}")"
upstream_sha="$(git rev-parse --verify "refs/remotes/$UPSTREAM_REMOTE/$UPSTREAM_BRANCH^{commit}")"
upstream_short="$(printf '%s' "$upstream_sha" | cut -c1-10)"
base_short="$(printf '%s' "$base_sha" | cut -c1-10)"
old_pin="$(read_pin_key "$base_sha" commit)"

log "Fork $BASE_BRANCH:     $base_sha"
log "Upstream $UPSTREAM_BRANCH: $upstream_sha"
log "Pinned upstream: ${old_pin:-<none>}"

if git merge-base --is-ancestor "$upstream_sha" "$base_sha"; then
	log "Upstream is already merged into $ORIGIN_REMOTE/$BASE_BRANCH. Nothing to do."
	summary "Up to date: godotengine/godot@$upstream_short is already merged into $BASE_BRANCH."
	exit 0
fi

new_commits="$(git rev-list --count "$base_sha..$upstream_sha")"
branch="$SYNC_BRANCH_PREFIX$(date -u +%Y%m%d)-$upstream_short"
log "$new_commits upstream commit(s) to merge, on branch $branch."

if ! is_true "$FORCE"; then
	existing_branch=""
	for ref in $(git ls-remote --heads "$ORIGIN_REMOTE" | awk '{ print $2 }'); do
		case "$ref" in
		"refs/heads/$SYNC_BRANCH_PREFIX"*"-$upstream_short")
			existing_branch="${ref#refs/heads/}"
			;;
		esac
	done
	if [ -n "$existing_branch" ]; then
		log "Sync branch $existing_branch for this upstream commit already exists on $ORIGIN_REMOTE. Nothing to do (FORCE=1 to redo)."
		summary "Already proposed: $existing_branch merges godotengine/godot@$upstream_short."
		exit 0
	fi
fi

# --- Merge --------------------------------------------------------------------------------------------

orig_ref="$(git symbolic-ref --quiet --short HEAD || git rev-parse HEAD)"
created_branch=""
keep_branch=0
body_file="$(mktemp)"

cleanup() {
	local status=$?
	rm -f "$body_file"
	if [ -f "$(git rev-parse --git-path MERGE_HEAD)" ]; then
		git merge --abort || true
	fi
	if [ -n "$created_branch" ]; then
		git checkout -q "$orig_ref" || true
		if [ "$keep_branch" != 1 ]; then
			git branch -q -D "$created_branch" || true
		fi
	fi
	exit "$status"
}
trap cleanup EXIT

git checkout -q -B "$branch" "$base_sha"
created_branch="$branch"

merge_msg="Merge upstream godotengine/godot@$upstream_short into $BASE_BRANCH"
# --no-verify: local hooks must not run over the whole upstream diff.
if git merge --no-ff --no-edit --no-verify -m "$merge_msg" "$upstream_sha"; then
	merged=1
else
	merged=0
fi

if [ "$merged" != 1 ]; then
	conflicts="$(git diff --name-only --diff-filter=U)"
	git merge --abort
	if [ -z "$conflicts" ]; then
		die "git merge failed without conflicting files; see the log above."
	fi
	conflict_count="$(printf '%s\n' "$conflicts" | wc -l | tr -d ' ')"
	marker="<!-- fork-sync upstream=$upstream_sha base=$base_sha -->"
	{
		printf '%s\n\n' "$marker"
		printf 'Merging upstream `godotengine/godot@%s` into `%s` (`%s`) conflicts in %s file(s), so no sync PR was opened.\n\n' \
			"$upstream_short" "$BASE_BRANCH" "$base_short" "$conflict_count"
		printf 'Conflicting files:\n\n'
		printf '%s\n' "$conflicts" | sed -n '1,200p' | sed 's/^/- `/; s/$/`/'
		if [ "$conflict_count" -gt 200 ]; then
			printf -- '- ... and %s more\n' "$((conflict_count - 200))"
		fi
		printf '\nResolve it locally as described in `misc/fork/README.md` ("Resolving a conflicted sync"), then open a PR against `%s` in this repository.\n' "$BASE_BRANCH"
		printf 'The daily sync updates this issue while the conflict persists and closes it once a sync PR is opened.\n'
		if [ -n "$RUN_URL" ]; then
			printf '\nRun: %s\n' "$RUN_URL"
		fi
	} >"$body_file"

	warn "Merge conflicts in $conflict_count file(s)."
	printf '%s\n' "$conflicts"
	summary "Merge conflicts in $conflict_count file(s) when merging godotengine/godot@$upstream_short."

	if is_dry_run; then
		log "DRY_RUN: would open or update the issue \"$CONFLICT_ISSUE_TITLE\" in $REPO with:"
		cat "$body_file"
		exit 0
	fi

	issue="$(find_conflict_issue)"
	if [ -z "$issue" ]; then
		gh issue create --repo "$REPO" --title "$CONFLICT_ISSUE_TITLE" --body-file "$body_file"
	elif gh issue view "$issue" --repo "$REPO" --json body --jq .body | grep -qF -- "$marker"; then
		log "Issue #$issue already reports this conflict."
	else
		gh issue edit "$issue" --repo "$REPO" --body-file "$body_file"
		gh issue comment "$issue" --repo "$REPO" \
			--body "Still conflicting with godotengine/godot@$upstream_short ($conflict_count file(s)); the list above is updated."
	fi
	exit 0
fi

# --- Success: pin, push, PR ---------------------------------------------------------------------------

write_pin "$upstream_sha" "$(date -u +%Y-%m-%d)"
git add -- "$PIN_FILE"
git commit -q --no-verify -m "Update upstream pin to godotengine/godot@$upstream_short"

{
	printf 'Merges %s new upstream commit(s) from `godotengine/godot` `%s` into `%s`.\n\n' \
		"$new_commits" "$UPSTREAM_BRANCH" "$BASE_BRANCH"
	printf -- '- New upstream pin: `%s`\n' "$upstream_sha"
	if [ -n "$old_pin" ]; then
		printf -- '- Previous pin: `%s`\n' "$old_pin"
		printf -- '- Upstream changes: https://github.com/godotengine/godot/compare/%s...%s\n' "$old_pin" "$upstream_sha"
	fi
	printf -- '- `.github/UPSTREAM_PIN` is updated in the last commit.\n\n'
	printf 'Merge it with a merge commit (not squash or rebase) so upstream history stays intact.\n\n'
	printf 'If no Fork CI checks show up, the PR was opened with the default GITHUB_TOKEN, which does not trigger workflows: run Fork CI on `%s` from the Actions tab, or set the FORK_SYNC_TOKEN secret (see `misc/fork/README.md`).\n' "$branch"
	if [ -n "$RUN_URL" ]; then
		printf '\nRun: %s\n' "$RUN_URL"
	fi
} >"$body_file"
pr_title="Sync with upstream godotengine/godot@$upstream_short"

if is_dry_run; then
	log "DRY_RUN: the merge is clean. Would push $branch to $ORIGIN_REMOTE and open a PR in $REPO ($branch -> $BASE_BRANCH):"
	log "  $pr_title"
	cat "$body_file"
	summary "Dry run: godotengine/godot@$upstream_short merges cleanly ($new_commits commit(s))."
	exit 0
fi

push_refspec="refs/heads/$branch:refs/heads/$branch"
if is_true "$FORCE"; then
	push_refspec="+$push_refspec"
fi
if ! git push "$ORIGIN_REMOTE" "$push_refspec"; then
	die "Pushing $branch failed. Note: when upstream changed .github/workflows/, the push needs a FORK_SYNC_TOKEN with Workflows write access (see misc/fork/README.md)."
fi
keep_branch=1

# With FORCE=1 the branch may already have an open PR; reuse it.
pr_url="$(gh pr list --repo "$REPO" --state open --base "$BASE_BRANCH" --head "$branch" --json url --jq '.[0].url // empty')"
if [ -n "$pr_url" ]; then
	gh pr edit "$pr_url" --repo "$REPO" --title "$pr_title" --body-file "$body_file"
	log "Updated $pr_url"
else
	pr_url="$(gh pr create --repo "$REPO" --base "$BASE_BRANCH" --head "$branch" --title "$pr_title" --body-file "$body_file")"
	log "Opened $pr_url"
fi
pr_number="${pr_url##*/}"
summary "Opened $pr_url ($new_commits upstream commit(s))."

# Close sync PRs from earlier runs that were never merged; this one supersedes them.
old_prs="$(gh pr list --repo "$REPO" --state open --base "$BASE_BRANCH" --limit 100 \
	--json number,headRefName,isCrossRepository \
	--jq ".[] | select(.isCrossRepository == false and (.headRefName | startswith(\"$SYNC_BRANCH_PREFIX\")) and .headRefName != \"$branch\") | .number")"
for number in $old_prs; do
	if [ "$number" = "$pr_number" ]; then
		continue
	fi
	log "Closing superseded sync PR #$number."
	gh pr close "$number" --repo "$REPO" --delete-branch --comment "Superseded by #$pr_number."
done

# A conflict reported earlier is resolved now.
issue="$(find_conflict_issue)"
if [ -n "$issue" ]; then
	gh issue close "$issue" --repo "$REPO" --comment "Upstream merges cleanly again: see #$pr_number."
fi
