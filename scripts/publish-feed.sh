#!/usr/bin/env bash
# Publish the packages of one build on the gh-pages branch, in a directory named
# after the commit. An image only reads the directory of its own build, so the
# kernel modules there always fit it. Tagged builds stay, of the others the
# newest $KEEP do. The branch has a single commit, old packages take no space.
set -euo pipefail

src=${1:?usage: publish-feed.sh PACKAGES_DIR BUILD_ID}
id=${2:?usage: publish-feed.sh PACKAGES_DIR BUILD_ID}
keep=${KEEP:-15}
url=${FEED_REMOTE:-$(git remote get-url origin)}

[ -s "$src/targets/rtl8197d/generic/packages/packages.adb" ] || { echo "no package index in $src" >&2; exit 1; }

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
if git ls-remote --exit-code "$url" refs/heads/gh-pages >/dev/null; then
	git clone -q --depth 1 --branch gh-pages "$url" "$work/old"
	rm -rf "$work/old/.git"
else
	mkdir "$work/old"
fi
cd "$work/old"

rm -rf "${id:?}"
mkdir "$id"
cp -r "$OLDPWD/$src/packages" "$OLDPWD/$src/targets" "$id/"
date -u +%s > "$id/built"

# Released images whose directory has another name than the tagged commit
released="860d44f 0482efc"
tagged=$(git ls-remote --tags "$url" | cut -c1-7; printf '%s\n' $released)
n=0
while read -r _ dir; do
	n=$((n + 1))
	[ "$n" -le "$keep" ] || grep -qxF "$dir" <<<"$tagged" || rm -rf "${dir:?}"
done < <(for f in */built; do echo "$(cat "$f") ${f%/built}"; done | sort -rn)

touch .nojekyll
{
	echo '<!DOCTYPE html><meta charset="utf-8"><title>Smart Box One packages</title>'
	echo '<h1>Smart Box One packages</h1><p>Package repositories for apk, one per build:</p><ul>'
	for f in */built; do echo "<li>${f%/built}, $(date -u -d "@$(cat "$f")" +%F)</li>"; done | sort -t, -k2 -r
	echo '</ul>'
} > index.html

git init -q -b gh-pages
git add -A
git -c user.name=github-actions -c user.email=41898282+github-actions[bot]@users.noreply.github.com commit -q -m "Packages up to build $id"
git push -q --force "$url" gh-pages || { sleep 10; git push -q --force "$url" gh-pages; }
du -sh --exclude=.git .
