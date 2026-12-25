# Releases of the phone app

The app is not in the Play Store. Every version is a GitHub release `app-vX.Y.Z` with two files:
`Aria.apk` and `app-manifest.json` (version, SHA-256, size and what is new).

| Address | Leads to |
|---|---|
| <https://aria.madhukartemba.in/app> | the newest `Aria.apk`, for installing it the first time |
| <https://aria.madhukartemba.in/app.json> | the newest `app-manifest.json`, which the app reads |

Both are redirects in `website/public/_redirects` (on `main`) to GitHub's `releases/latest`, so a
new release needs no change there. That is why **only app releases may be marked "latest"**:
publish anything else with `--latest=false`.

## Publishing one

```bash
printf -- '- Speakers in a group are easier to read\n' > /tmp/notes.md
tools/release_app.sh 0.2.0 /tmp/notes.md --dry-run     # everything but publishing
tools/release_app.sh 0.2.0 /tmp/notes.md
```

It needs a clean, pushed branch, Flutter, Android's build-tools, `gh` (logged in) and the signing key.

## The signing key

Android installs an update only if it has the same signer as the app on the phone. Whoever loses the
key cannot update any phone again: everyone would have to uninstall the app first. **Keep a copy of
both files somewhere safe, and never commit them.**

- `upload-keystore.jks`: the key
- `key.properties`: its path (`storeFile`), `storePassword`, `keyAlias`, `keyPassword`

`app/android/key.properties` is that second file or a link to it; git ignores it. To publish from another
computer, copy both there and change `storeFile`. `release_app.sh` refuses any other key. Without
the files the app still builds, signed with the computer's debug key: fine for trying things, but
it cannot be updated to a release, only replaced (uninstall it first).

## In the app

`lib/updater.dart` asks when the app is opened, every 15 minutes while it is open, and on **⋮ → Check for
updates**. A new version shows as a card above the speakers; "Later" hides it until the next one.
The APK is downloaded from this repository's release, checked against size and SHA-256, and handed
to Android's installer (`Updater.kt`), which asks the user.
