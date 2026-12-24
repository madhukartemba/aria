#!/usr/bin/env bash
# Publishes the phone app as a GitHub release (docs/app-release.md):
#
#   tools/release_app.sh 0.2.0 notes.md [--dry-run]
#
# notes.md: what is new for the user, a line starting with "- " for each thing. The app shows them.
# Tests, sets the version, builds, checks signer and version, commits, pushes, publishes, and looks
# whether phones find it. --dry-run stops before the commit and leaves the APK in app/build/release.
set -euo pipefail
cd "$(dirname "$0")/.."

# The key every release has to be signed with; phones refuse an update signed with another one.
CERT=65b7373868fc9b6356e8c7139b5cf42d0b21ce6ccd293ce4ff80b16c3908a4cd
REPO=madhukartemba/aria
OUT=app/build/release

die() { echo "release: $*" >&2; exit 1; }
step() { printf '\n==> %s\n' "$*"; }
sdk_tool() {
    command -v "$1" && return
    local d
    for d in "${ANDROID_HOME:-}" "$HOME/Library/Android/sdk" "$HOME/Android/Sdk" /opt/homebrew/share/android-commandlinetools; do
        if [[ -n "$d" && -d "$d/build-tools" ]]; then find "$d/build-tools" -name "$1" -type f; fi
    done | sort -V | tail -1
}

VERSION=${1:-} NOTES=${2:-} DRY=${3:-}
[[ $VERSION =~ ^[0-9]+\.[0-9]+\.[0-9]+$ && -f $NOTES && ( -z $DRY || $DRY == --dry-run ) ]] ||
    die "usage: tools/release_app.sh X.Y.Z notes.md [--dry-run]"
grep -q '^- ' "$NOTES" || die "$NOTES has no line that starts with \"- \""
TAG=app-v$VERSION

step "Checking"
APKSIGNER=$(sdk_tool apksigner) AAPT2=$(sdk_tool aapt2)
[[ -n $APKSIGNER && -n $AAPT2 ]] || die "Android's build-tools are missing"
[[ -f app/android/key.properties ]] || die "app/android/key.properties is missing (docs/app-release.md)"
[[ -z $(git status --porcelain) ]] || die "commit your changes first"
BRANCH=$(git symbolic-ref --short HEAD) || die "not on a branch"
git fetch -q origin "$BRANCH"
[[ $(git rev-parse HEAD) == $(git rev-parse "origin/$BRANCH") ]] || die "$BRANCH is not the same as on GitHub: push or pull"
# All tags, not only this branch's: a version must be above every one there has been.
LAST=$(git ls-remote --tags origin 'app-v*' | sed -n 's/.*refs\/tags\/app-v\([0-9.]*\)$/\1/p' | sort -V | tail -1)
[[ -z $LAST || ( $LAST != "$VERSION" && $(printf '%s\n%s\n' "$LAST" "$VERSION" | sort -V | tail -1) == "$VERSION" ) ]] ||
    die "$VERSION is not above $LAST"
echo "  ${LAST:-nothing yet} -> $VERSION, from $BRANCH"
(cd app && flutter analyze && flutter test --reporter failures-only)

step "Building"
undo() { git checkout -q -- app/pubspec.yaml; }
trap undo EXIT
BUILD=$(($(sed -n 's/^version: .*+//p' app/pubspec.yaml) + 1))
sed -i.bak "s/^version: .*/version: $VERSION+$BUILD/" app/pubspec.yaml && rm app/pubspec.yaml.bak
(cd app && flutter build apk --release)
rm -rf "$OUT" && mkdir -p "$OUT"
cp app/build/app/outputs/flutter-apk/app-release.apk "$OUT/Aria.apk"

signer=$("$APKSIGNER" verify --print-certs "$OUT/Aria.apk" | sed -n 's/.*certificate SHA-256 digest: //p' | sort -u)
[[ $signer == "$CERT" ]] || die "signed with another key: $signer"
badge=$("$AAPT2" dump badging "$OUT/Aria.apk" | awk 'NR == 1')
[[ $badge == *"name='org.ariaspeaker.aria' versionCode='$BUILD' versionName='$VERSION'"* ]] || die "wrong version: $badge"
python3 - "$VERSION" "$NOTES" "$OUT" <<'PY'
import hashlib, json, sys
version, notes, out = sys.argv[1:]
apk = open(f"{out}/Aria.apk", "rb").read()
changes = [line[2:].strip() for line in open(notes, encoding="utf-8") if line.startswith("- ")]
json.dump({"app": "aria", "version": version, "sha256": hashlib.sha256(apk).hexdigest(), "size": len(apk),
           "changes": changes}, open(f"{out}/app-manifest.json", "w", encoding="utf-8"), ensure_ascii=False, indent=2)
PY
echo "  signer and version are right"
cat "$OUT/app-manifest.json"; echo
if [[ -n $DRY ]]; then
    step "Dry run: nothing published. The app is $OUT/Aria.apk"
    exit 0
fi

step "Publishing"
git commit -qm "App $VERSION" app/pubspec.yaml
trap - EXIT
git push -q origin "HEAD:$BRANCH"
# Only the app's releases may be "latest": aria.madhukartemba.in/app and /app.json lead there.
gh release create "$TAG" -R $REPO --target "$(git rev-parse HEAD)" --title "Aria app $VERSION" \
    --notes-file "$NOTES" --latest "$OUT/Aria.apk" "$OUT/app-manifest.json"

step "Looking for it as a phone does"
for url in https://aria.madhukartemba.in/app.json https://github.com/$REPO/releases/latest/download/app-manifest.json; do
    for _ in 1 2 3 4 5 6; do
        curl -fsL "$url" 2>/dev/null | cmp -s - "$OUT/app-manifest.json" && { echo "  $url: found"; continue 2; }
        sleep 5
    done
    die "$url does not lead to $VERSION yet; the release itself is published"
done
curl -fsL "https://github.com/$REPO/releases/download/$TAG/Aria.apk" | cmp - "$OUT/Aria.apk" && echo "  the download is the same file"
