#!/usr/bin/env bash
# Replaces the nightly pre-release: publish-nightly.sh <commit> <file>... with GH_REPO and GH_TOKEN set. The new release is a draft
# with a tag of its own until every file is uploaded, so the published nightly stays where it is when a step before that fails.
set -euo pipefail

sha=$1
shift
next=nightly-next

remove() {
    if gh release view "$1" >/dev/null 2>&1; then
        gh release delete "$@" --yes
    fi
}

workflows() {
    gh api "repos/${GH_REPO}/contents/.github?ref=$1" --jq '.[] | select(.name == "workflows") | .sha'
}

# The draft of a run that failed halfway.
remove "${next}"

if ! gh release create "${next}" --draft --prerelease --target "${sha}" --title "Nightly ${sha:0:7}" \
    --notes "Built from main at ${sha} on $(date -u +%Y-%m-%d)."; then
    # GitHub lets no workflow's token release a commit whose workflows differ from those of the default branch, which happens when they
    # change on main while the nightly runs. The next night publishes main as it is then.
    main=$(gh api "repos/${GH_REPO}" --jq .default_branch)
    built=$(workflows "${sha}")
    current=$(workflows "${main}")
    if [ "${built}" = "${current}" ]; then
        exit 1
    fi
    reason="the workflows on ${main} are no longer those of ${sha}, so GitHub does not let this run release it; the published nightly stays"
    if [ "${GITHUB_EVENT_NAME}" = schedule ]; then
        echo "::warning::${reason}"
        exit 0
    fi
    echo "::error::${reason}"
    exit 1
fi

gh release upload "${next}" "$@"
remove nightly --cleanup-tag
gh release edit "${next}" --tag nightly --draft=false --latest=false
