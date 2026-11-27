#!/bin/sh
set -eu

tag=${name:-}
printf '%s\n' "$tag" | grep -Eq '^v(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)$' ||
    { echo 'Usage: make release name=vX.Y.Z' >&2; exit 2; }
git diff --quiet && git diff --cached --quiet ||
    { echo 'Commit tracked changes before releasing.' >&2; exit 1; }
commit=$(git rev-parse HEAD)
remote=$(git ls-remote origin refs/heads/main)
remote=${remote%%[[:space:]]*}
[ "$commit" = "$remote" ] ||
    { echo 'The release commit must be the current origin/main.' >&2; exit 1; }

if gh release view "$tag" --json isDraft,targetCommitish > /dev/null 2>&1; then
    draft=$(gh release view "$tag" --json isDraft,targetCommitish \
        --jq 'select(.isDraft) | .targetCommitish')
    [ "$draft" = "$commit" ] ||
        { echo 'An existing release points to a different commit or is already published.' >&2; exit 1; }
else
    gh release create "$tag" --draft --target "$commit" --title "$tag" --generate-notes
fi
gh workflow run release.yml --ref main -f "tag=$tag"
