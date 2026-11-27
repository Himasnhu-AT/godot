# Fork maintenance (Himasnhu-AT/godot)

This repository is a fork of [godotengine/godot](https://github.com/godotengine/godot) that adds the
`modules/ai_assistant` module (in-editor AI agents, tools and MCP). This folder holds the scripts that keep
the fork in sync with upstream and the notes for its CI.

**Rule: no PR, issue or push ever targets godotengine/godot.** All work happens inside the fork:

- Run `gh repo set-default Himasnhu-AT/godot` once in every clone. Without it, `gh pr create` in a fork
  clone defaults to the *parent* repository.
- Still pass `--repo Himasnhu-AT/godot` to every `gh` command (scripts here always pass
  `--repo "$REPO"` and refuse to run with `REPO=godotengine/*`).
- Keep the `upstream` remote fetch-only: `git remote set-url --push upstream DISABLED`.

## Layout

| Path | Purpose |
|---|---|
| `.github/UPSTREAM_PIN` | Upstream commit the fork's `master` is based on (`key=value` lines: `repository`, `branch`, `commit`, `date`). |
| `.github/workflows/fork_ci.yml` | "🤖 Fork CI": static checks, Linux and macOS editor builds, tests. |
| `.github/workflows/fork_upstream_sync.yml` | "🔄 Upstream sync": daily merge of upstream `master` through a PR. |
| `misc/fork/sync_upstream.sh` | The sync logic, used by the workflow and runnable locally. |
| `misc/fork/disable_upstream_workflows.sh` | Switches off upstream's heavy workflows on the fork. |

Upstream workflow and action files are never edited, so upstream merges stay conflict-free; fork-only
files use the `fork_` prefix or live under `misc/fork/`.

Branches: `master` is the fork's default branch, `ai/**` holds feature work, `sync/upstream-<YYYYMMDD>-<sha>`
are sync branches created by the bot.

## Enabling Actions on the fork

GitHub disables workflows on a new fork until you turn them on:

1. Open the fork's **Actions** tab and click **I understand my workflows, go ahead and enable them**.
2. **Settings → Actions → General**:
   - *Actions permissions*: allow all actions (Fork CI uses `tj-actions/changed-files` and `j178/prek-action`).
   - *Workflow permissions*: tick **Allow GitHub Actions to create and approve pull requests** (needed for the
     sync PR when it is opened with the default `GITHUB_TOKEN`).
3. Scheduled workflows on forks start disabled too: open **Actions → 🔄 Upstream sync** and enable it if
   GitHub shows a banner. GitHub also pauses schedules after 60 days without repository activity.
4. Switch off upstream's own CI, which Fork CI replaces (needs admin rights; review the list first):

   ```sh
   misc/fork/disable_upstream_workflows.sh --dry-run
   misc/fork/disable_upstream_workflows.sh            # --enable undoes it
   ```

   It disables `runner.yml` (the only upstream workflow started by pushes and PRs) and the platform build
   workflows it calls: `linux_builds.yml`, `macos_builds.yml`, `windows_builds.yml`, `android_builds.yml`,
   `ios_builds.yml`, `visionos_builds.yml` and `web_builds.yml`. `static_checks.yml` stays enabled for manual
   runs. (Upstream also honors a `DISABLE_GODOT_CI` repository variable that skips `runner.yml`'s jobs;
   disabling the workflows is more explicit.)

## Fork CI

`.github/workflows/fork_ci.yml` runs on pushes to `master`, `ai/**` and `sync/**`, on pull requests and on
demand. Every job is guarded with `if: github.repository == 'Himasnhu-AT/godot'`, so nothing runs on other
forks of this fork. Runs on the same ref cancel each other.

1. **📊 Static checks**: the `.gitignore` check and pre-commit hooks (via prek) on the changed files, as in
   upstream's `static_checks.yml`. On pull requests the builds below are skipped when no source file changed
   (`.github/changed_files.yml`).
2. **🐧 Linux editor**: `target=editor dev_build=yes tests=yes` with upstream's `godot-deps`, cache and build
   actions; runs the AI tests (`--test --test-case="*[AI]*"`), the full unit test suite and the class reference
   check (`--doctool`, then `git diff --exit-code doc/ modules/`).
3. **🍎 macOS editor**: arm64 `target=editor dev_build=yes tests=yes` with `vulkan=no angle=no accesskit=no`
   (the same flags as the local build in `modules/ai_assistant/README.md`); runs the AI tests.

No export templates and no Windows, Android, iOS or web builds. A PR from an `ai/**` or `sync/**` branch of
this repository gets both a push run and a pull request run.

## Upstream sync

`.github/workflows/fork_upstream_sync.yml` runs daily at 04:17 UTC and on demand (with a *dry_run* input)
and calls `misc/fork/sync_upstream.sh`, which:

1. fetches `master` from `https://github.com/godotengine/godot.git` (remote `upstream`, push disabled);
2. stops if upstream `master` is already an ancestor of `origin/master`, or if a sync branch for the same
   upstream commit already exists (`FORCE=1` redoes it);
3. creates `sync/upstream-<YYYYMMDD>-<sha>` from `origin/master` and runs `git merge --no-ff upstream/master`;
4. **on conflict**: runs `git merge --abort` and opens one issue titled *"Upstream sync blocked: merge
   conflicts with godotengine/godot master"* listing the conflicting files, or updates that issue if it is
   already open;
5. **on success**: sets `commit=` and `date=` in `.github/UPSTREAM_PIN`, commits, pushes the branch and opens a
   PR against `master` in this repository. Sync PRs from earlier runs that are still open are closed with a
   comment pointing to the new one (and their branches deleted), and an open conflict issue is closed.

Merge sync PRs with a **merge commit**, never squash or rebase: the merge commit is what makes the next sync
see upstream's history as already merged.

### Token

The workflow uses `secrets.FORK_SYNC_TOKEN` when it is set, and the default `GITHUB_TOKEN` otherwise. Pushes
and PRs made with `GITHUB_TOKEN` don't trigger other workflows, so a sync PR opened with it gets no Fork CI
run (start one from **Actions → 🤖 Fork CI → Run workflow** on the sync branch). `GITHUB_TOKEN` also can't push
commits that touch `.github/workflows/`, which upstream changes from time to time. For both, create a
fine-grained personal access token limited to **this fork only** with read and write access to *Contents*,
*Pull requests*, *Issues* and *Workflows*, and store it as the repository secret `FORK_SYNC_TOKEN`.

### Running it locally

From a clean checkout (needs the `gh` CLI logged in unless `DRY_RUN=1`):

```sh
DRY_RUN=1 misc/fork/sync_upstream.sh    # merge in a temporary branch and report; no push, no gh calls
misc/fork/sync_upstream.sh              # the real thing, like the workflow
```

The script returns to the branch you were on. See its header for the environment variables (`REPO`,
`BASE_BRANCH`, `UPSTREAM_URL`, ...).

## Resolving a conflicted sync

When the sync issue reports conflicts, merge by hand and open the PR inside the fork:

```sh
gh repo set-default Himasnhu-AT/godot
git fetch origin master
git fetch --no-tags upstream master
SHA="$(git rev-parse upstream/master)"
BRANCH="sync/upstream-$(date -u +%Y%m%d)-$(printf '%s' "$SHA" | cut -c1-10)"
git switch -c "$BRANCH" origin/master
git merge --no-ff upstream/master
# Fix the conflicts, then build and run the tests (see modules/ai_assistant/README.md).
git add <resolved files>
git commit                                  # concludes the merge
# Update the pin: set commit=$SHA and date=<today, UTC> in .github/UPSTREAM_PIN.
sed -i.bak -e "s/^commit=.*/commit=$SHA/" -e "s/^date=.*/date=$(date -u +%Y-%m-%d)/" .github/UPSTREAM_PIN
rm .github/UPSTREAM_PIN.bak
git commit -m "Update upstream pin to godotengine/godot@$(printf '%s' "$SHA" | cut -c1-10)" .github/UPSTREAM_PIN
git push -u origin "$BRANCH"
gh pr create --repo Himasnhu-AT/godot --base master --head "$BRANCH" --title "Sync with upstream godotengine/godot@$(printf '%s' "$SHA" | cut -c1-10)"
```

Merge that PR with a merge commit. The next daily run sees upstream as merged (or merges only newer
commits) and closes the conflict issue once a sync PR goes through cleanly; close it by hand otherwise.
