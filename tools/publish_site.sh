#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
# Copyright (C) 2026 Charles Vestal (from fm1-fomni)
# Build a firmware's release VERSION, its emulator and its site (tools/make_site.py), and push the site to the
# gh-pages branch of the app's repository, replacing what was there (the branch holds only the generated site).
#   tools/publish_site.sh APP_DIR VERSION [PACKAGE]
# PACKAGE: a release package made elsewhere (the attested one from the release's workflow), on the site in place of
# a local release build.
set -e
HERE="$(cd "$(dirname "$0")/.." && pwd)"
APP="$(cd "${1:?usage: tools/publish_site.sh APP_DIR VERSION}" && pwd)"
V="${2:?usage: tools/publish_site.sh APP_DIR VERSION}"
PY="${PYTHON:-python3}"
NAME="$(sed -n 's/^name *= *"\([^"]*\)".*/\1/p' "$APP/fm1.toml" | tr 'A-Z' 'a-z')"
if [ -z "${JIELI_TOOLCHAIN:-}" ] && [ -d "$HERE/.toolchain/jieli/toolchain" ]; then
    export JIELI_TOOLCHAIN="$HERE/.toolchain/jieli/toolchain"
fi
if [ -z "${AC79_SDK:-}" ] && [ -d "$HOME/fw-AC79_AIoT_SDK" ]; then
    export AC79_SDK="$HOME/fw-AC79_AIoT_SDK"
fi
REMOTE="$(git -C "$APP" remote get-url origin)"
BRANCH="$(git -C "$APP" rev-parse --abbrev-ref HEAD 2>/dev/null || true)"
if [ "${ALLOW_ANY_BRANCH:-0}" != "1" ]; then
    if [ "$V" != "unstable" ] && [ "$BRANCH" = "dev" ]; then
        echo "publish_site.sh: refusing to publish numbered release $V from 'dev' branch — switch to 'main' (or set ALLOW_ANY_BRANCH=1)" >&2
        exit 1
    fi
fi
PREV_TMP="$(mktemp -d)"
trap 'rm -rf "$PREV_TMP"' EXIT
HAS_PREV=0
if git clone -q --depth 1 -b gh-pages "$REMOTE" "$PREV_TMP/gh" 2>/dev/null; then
    HAS_PREV=1
fi
if [ -n "${3:-}" ]; then
    PKG="$(cd "$(dirname "$3")" && pwd)/$(basename "$3")"
    [ -f "$PKG" ] || { echo "publish_site.sh: no package $3"; exit 1; }
elif [ "$V" = "unstable" ]; then
    "$PY" "$HERE/tools/build.py" "$APP"
    PKG="$APP/build/$NAME.fwsc"
else
    "$PY" "$HERE/tools/build.py" "$APP" --release "$V"
    PKG="$APP/build/$NAME-$V.fwsc"
fi
if command -v emcc >/dev/null 2>&1; then
    if [ "$V" = "unstable" ]; then
        "$PY" "$HERE/tools/build.py" "$APP" --web
    else
        "$PY" "$HERE/tools/build.py" "$APP" --web --release "$V"
    fi
elif [ "$V" = "unstable" ] && [ "$HAS_PREV" = "1" ] && [ -f "$PREV_TMP/gh/emu-dev/app.wasm" ]; then
    echo "publish_site.sh: emcc not found; reusing existing gh-pages emu-dev/ for unstable publish"
    rm -rf "$APP/build/emu"
    cp -R "$PREV_TMP/gh/emu-dev" "$APP/build/emu"
elif [ "$V" = "unstable" ] && [ "$HAS_PREV" = "1" ] && [ -f "$PREV_TMP/gh/emu/app.wasm" ]; then
    echo "publish_site.sh: emcc not found; reusing existing gh-pages emu/ for unstable publish"
    rm -rf "$APP/build/emu"
    cp -R "$PREV_TMP/gh/emu" "$APP/build/emu"
else
    echo "publish_site.sh: emcc not found (required for --web build)" >&2
    exit 1
fi
if [ "$HAS_PREV" = "1" ]; then
    "$PY" "$HERE/tools/make_site.py" "$APP" "$PKG" "$V" "$APP/build/site" --prev-site "$PREV_TMP/gh"
else
    "$PY" "$HERE/tools/make_site.py" "$APP" "$PKG" "$V" "$APP/build/site"
fi
SHA="$(git -C "$APP" rev-parse --short HEAD)"
cd "$APP/build/site"
rm -rf .git
git init -q -b gh-pages
git add -A
git commit -q -m "Site for $NAME $V (from $SHA)"
git push -q -f "$REMOTE" gh-pages
rm -rf .git
# ask GitHub Pages to build it now: a push alone has left the first deploy stuck on "building"
REPO="$(printf %s "$REMOTE" | sed -E 's#(git@github.com:|https://github.com/)##; s#\.git$##')"
gh api -X POST "repos/$REPO/pages/builds" >/dev/null 2>&1 || echo "(could not ask GitHub Pages to build: check the repository's Pages settings)"
echo "pushed the site for $NAME $V to gh-pages"
