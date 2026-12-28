#!/bin/sh
# version.sh - print the tag of VERSION in the Makefile and if it is new, which means
# that no published release has it. For release.yml. Needs gh, GH_TOKEN and GH_REPO.
set -e
cd "$(dirname "$0")/.."
version=$(sed -n 's/^VERSION = //p' Makefile)
echo "$version" | grep -qxE '[0-9]+\.[0-9]+\.[0-9]+' || { echo "bad VERSION: $version" >&2; exit 1; }
# Without --paginate only the newest 100 are seen. If gh fails, so does this script.
published=$(gh api --paginate "repos/$GH_REPO/releases?per_page=100" --jq '.[] | select(.draft | not) | .tag_name')
new=yes
if echo "$published" | grep -qxF "v$version"; then
	new=no
	echo "v$version is published already: nothing to do" >&2
fi
# Nobody should be told to install another version than this one. A draft with the
# wrong README.md would only be noticed later.
old=$(grep -oE '(download/v|tiny-)[0-9]+\.[0-9]+\.[0-9]+' README.md | grep -vxF -e "download/v$version" -e "tiny-$version" || true)
[ -z "$old" ] || { echo "README.md names another version than $version: $old" >&2; exit 1; }
echo "tag=v$version"
echo "new=$new"
