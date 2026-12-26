#!/usr/bin/env bash
# Writes the text of the GitHub Release for a tag of the hub. Used by .github/workflows/hub-release.yml, and works in any
# clone that has the full history and the tags:
#
#   src/hub/deploy/release-notes.sh hub-v1.2.3 sha256:<digest of the image> sha256:<digest of the manifests>
#
# The list has the commits on main that changed src/hub or src/ui since the previous tag of the hub. Pull requests are
# squashed, so that is one line for each. The notes that GitHub generates cannot be limited to folders, and would list the
# pull requests of the firmware as well.
set -euo pipefail

tag=${1:?tag}
image_digest=${2:?digest of the image}
manifests_digest=${3:?digest of the manifests}
repository=${GITHUB_REPOSITORY:-hwinther/lanot}
url=${GITHUB_SERVER_URL:-https://github.com}/$repository
paths=(src/hub src/ui)

number='(0|[1-9][0-9]*)'
release="^hub-v$number\.$number\.$number\$"
if ! [[ "$tag" =~ $release ]]; then
  echo "$tag is not a release of the hub, such as hub-v1.2.3" >&2
  exit 1
fi
for digest in "$image_digest" "$manifests_digest"; do
  if ! [[ "$digest" =~ ^sha256:[0-9a-f]{64}$ ]]; then
    echo "$digest is not a sha256 digest" >&2
    exit 1
  fi
done
git rev-parse --quiet --verify "refs/tags/$tag^{commit}" > /dev/null || { echo "There is no tag $tag" >&2; exit 1; }
if [ "$(git rev-parse --is-shallow-repository)" = true ]; then
  echo "The history is not complete" >&2
  exit 1
fi

version=${tag#hub-v}
# The highest version below this one, among the tags that this one builds on.
previous=$(git tag --list 'hub-v*' --merged "refs/tags/$tag" --sort=-version:refname |
  { grep -E "$release" || true; } | awk -v tag="$tag" 'found && !printed { print; printed = 1 } $0 == tag { found = 1 }')

range=refs/tags/$tag
since="This is the first release of the hub, so the list starts at the beginning."
if [ -n "$previous" ]; then
  range=refs/tags/$previous..refs/tags/$tag
  since="Since [$previous]($url/releases/tag/$previous), [all changes in the repository]($url/compare/$previous...$tag)."
fi
# Pull request numbers become links by themselves. The zero-width space keeps names such as @types/node from notifying anyone.
changes=$(git log --first-parent --format='- %s' "$range" -- "${paths[@]}" | sed 's/@/@\&#8203;/g')

cat << EOF
Release of [lanot-hub]($url/tree/$tag/src/hub), and not of the firmware, which has the tags \`v<version>\`.

## Changes

${changes:-No changes in the hub or the UI.}

The list has everything that changed \`src/hub\` or \`src/ui\`, where the page is that the hub serves. The devices serve it too, so some of it is about them. $since

## Published

| | Reference |
|---|---|
| Image | \`ghcr.io/$repository/hub:$version@$image_digest\` |
| Manifests for Flux | \`ghcr.io/$repository/manifests:$version@$manifests_digest\` |

Both are signed with cosign, without a key. The identity of the manifests is
\`$url/.github/workflows/container.yml@refs/tags/$tag\`. The image is signed in a shared workflow, so its identity is that workflow, and the repository and the tag are fields of their own:

\`\`\`sh
cosign verify ghcr.io/$repository/manifests@$manifests_digest \\
  --certificate-oidc-issuer https://token.actions.githubusercontent.com \\
  --certificate-identity $url/.github/workflows/container.yml@refs/tags/$tag

cosign verify ghcr.io/$repository/hub@$image_digest \\
  --certificate-oidc-issuer https://token.actions.githubusercontent.com \\
  --certificate-identity-regexp '^https://github\\.com/hwinther/reusable-workflows/\\.github/workflows/docker-container\\.yml@' \\
  --certificate-github-workflow-repository $repository \\
  --certificate-github-workflow-ref refs/tags/$tag
\`\`\`
EOF
