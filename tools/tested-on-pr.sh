#!/usr/bin/env bash
# Used by CI on pushes to main (APP_RULES "Budget": main runs skip tests the pull request already passed).
# Exits 0 when this commit came from a pull request whose head has the same file tree (the branch was up to
# date with main) and whose CI run passed the full test set, shown by STEP having succeeded. Otherwise exits 1
# and the full set runs again. Needs GH_TOKEN with actions: read and pull-requests: read.
# Usage: tools/tested-on-pr.sh "<workflow name>" "<name of a step that only runs in the full set>"
set -uo pipefail
wf=$1 step=$2 repo=$GITHUB_REPOSITORY
head=$(gh api "repos/$repo/commits/$GITHUB_SHA/pulls" --jq '[.[]|select(.merged_at!=null)][0].head.sha // empty') || exit 1
[ -n "$head" ] || { echo "No merged pull request for this commit"; exit 1; }
tree=$(git rev-parse "HEAD^{tree}")
head_tree=$(gh api "repos/$repo/git/commits/$head" --jq .tree.sha) || exit 1
[ "$tree" = "$head_tree" ] || { echo "Main differs from the tested pull request head $head"; exit 1; }
for id in $(gh api "repos/$repo/actions/runs?head_sha=$head&status=success&per_page=20" --jq ".workflow_runs[]|select(.name==\"$wf\")|.id"); do
  if gh api "repos/$repo/actions/runs/$id/jobs?per_page=50" --jq ".jobs[].steps[]|select(.name==\"$step\")|.conclusion" | grep -qx success; then
    echo "Pull request head $head passed the full set in run $id; skipping repeated tests"; exit 0
  fi
done
echo "No full passing run for $head"; exit 1
