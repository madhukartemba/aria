#!/usr/bin/env bash
# Publishes new firmware for all speakers (docs/firmware-release.md). They install it by themselves:
#
#   tools/release_firmware.sh 1.0.1 notes.md [--dry-run]
#
# notes.md: what is new for the user, a line starting with "- " for each thing. App and website show them.
# Tests, builds without the Wi-Fi credentials, signs, publishes the image, and at the end firmware/release.txt, which
# is where speakers look. --dry-run publishes nothing and leaves everything in firmware/build-release/out.
set -euo pipefail
cd "$(dirname "$0")/.."

REPO=madhukartemba/aria
OUT=firmware/build-release/out

die() { echo "release: $*" >&2; exit 1; }
step() { printf '\n==> %s\n' "$*"; }

VERSION=${1:-} NOTES=${2:-} DRY=${3:-}
[[ $VERSION =~ ^[0-9]+\.[0-9]+\.[0-9]+$ && -f $NOTES && ( -z $DRY || $DRY == --dry-run ) ]] ||
    die "usage: tools/release_firmware.sh X.Y.Z notes.md [--dry-run]"
NOTES=$(realpath "$NOTES")
TAG=fw-v$VERSION

step "Checking"
[[ -n $DRY || -z $(git status --porcelain) ]] || die "commit your changes first"
if [[ -z $DRY ]]; then
    [[ $(git symbolic-ref --short HEAD) == main ]] || die "speakers look at main: release from there"
    git fetch -q origin main
    [[ $(git rev-parse HEAD) == $(git rev-parse origin/main) ]] || die "main is not the same as on GitHub: push or pull"
fi
LAST=$(git ls-remote --tags origin 'fw-v*' | sed -n 's/.*refs\/tags\/fw-v\([0-9.]*\)$/\1/p' | sort -V | tail -1)
[[ -z $LAST || ( $LAST != "$VERSION" && $(printf '%s\n%s\n' "$LAST" "$VERSION" | sort -V | tail -1) == "$VERSION" ) ]] ||
    die "$VERSION is not above $LAST"
echo "  ${LAST:-nothing yet} -> $VERSION"
TMP=$(mktemp -d); trap 'rm -rf "$TMP"' EXIT
gcc -O2 -Wall -Wextra -Ifirmware/main -o "$TMP/test" firmware/test/update_test.c firmware/main/update_core.c
"$TMP/test" | tail -1

step "Building"
command -v idf.py >/dev/null || . "${IDF_PATH:-$HOME/esp/esp-idf}/export.sh" >/dev/null
export IDF_CCACHE_ENABLE=1   # from scratch all the same, but what has not changed is not compiled again
rm -rf firmware/build-release firmware/sdkconfig.release && mkdir -p "$OUT"
IMAGES=() SUMS=()
build() {   # CONFIG_ARIA_BOARD, more arguments for idf.py
    local board=$1; shift
    echo "  $board"
    (cd firmware && ARIA_RELEASE=1 ARIA_VERSION=$VERSION idf.py -B "build-release/$board" -D SDKCONFIG="$PWD/build-release/$board.sdkconfig" "$@" build) > "$TMP/log" 2>&1 ||
        { tail -40 "$TMP/log"; die "the build for $board failed"; }
    grep -qx "CONFIG_ARIA_BOARD=\"$board\"" "firmware/build-release/$board.sdkconfig" || die "that is not the build for $board"
    cp "firmware/build-release/$board/aria.bin" "$OUT/aria-$board.bin"
    IMAGES+=("$OUT/aria-$board.bin") SUMS+=("$board=$OUT/aria-$board.bin")
}
build s3-pro
build s3-modules -D ARIA_BOARD=modules
tools/sign_firmware.py "$VERSION" "$NOTES" "$OUT/release.txt" "${SUMS[@]}"
cat "$OUT/release.txt"
if [[ -n $DRY ]]; then
    step "Dry run: nothing published. Everything is in $OUT"
    exit 0
fi

step "Publishing the images"
# Never "latest": only the app's releases may be that (tools/release_app.sh).
gh release create "$TAG" -R $REPO --target "$(git rev-parse HEAD)" --title "Aria firmware $VERSION" \
    --notes-file "$NOTES" --latest=false "${IMAGES[@]}"
for image in "${IMAGES[@]}"; do
    for i in 1 2 3 4 5 6; do
        curl -fsL "https://github.com/$REPO/releases/download/$TAG/${image##*/}" | cmp -s - "$image" && break
        [[ $i != 6 ]] || die "${image##*/} cannot be downloaded; speakers have not been told about it"
        sleep 5
    done
done

step "Telling the speakers"
cp "$OUT/release.txt" firmware/release.txt
git add firmware/release.txt
git commit -qm "Firmware $VERSION"
git push -q origin main
git fetch -q origin tag "$TAG"   # or the next build here calls itself older than this release, and speakers with it go back to that
for _ in $(seq 40); do   # GitHub keeps the old one for up to five minutes
    curl -fsL "https://raw.githubusercontent.com/$REPO/main/firmware/release.txt" | cmp -s - firmware/release.txt && { echo "  speakers find it"; exit 0; }
    sleep 10
done
die "speakers do not see $VERSION yet; everything is published, so look again later"
