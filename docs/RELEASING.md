# Releasing

Releases are fully automated by [`.github/workflows/release.yml`](../.github/workflows/release.yml) with [semantic-release](https://semantic-release.gitbook.io) (configuration in [`.releaserc.json`](../.releaserc.json)).

On every push to `master`, the commits since the last `vX.Y.Z` tag are analysed:

| Commit type | Release |
|---|---|
| `fix:`, `perf:`, `revert:` | patch |
| `feat:` | minor |
| `BREAKING CHANGE` footer or `!` after the type | minor while on `0.x`, major from `1.0.0` |
| `docs:`, `chore:`, `ci:`, `refactor:`, `test:`, `style:`, `build:` | none |

When a release is due:

1. the Linux and Windows builds are compiled with `-DCRUSADER_VERSION=X.Y.Z`, tested (`tests/`, no game data) and packaged;
2. the PortMaster build is cross-compiled for aarch64 with Zig (`tools/portmaster/build.py`) and packaged with its launcher;
3. the Android APK (arm64-v8a) is built with Gradle (`android/`, `-PcrusaderVersion=X.Y.Z`, which sets `versionName` and a `versionCode` of `X*1000000 + Y*1000 + Z`);
4. `SHA256SUMS` is computed and a GitHub release `vX.Y.Z` is created with generated notes, the archives and the APK.

### Android signing key

Android installs an update only if it is signed with the same key as the installed app; otherwise the player has to uninstall first, which deletes `Android/data/org.crusader.noremorse/` (game data and saves). The release APK is therefore signed with a fixed key, read from these repository secrets (Settings → Secrets and variables → Actions):

| Secret | Value |
|---|---|
| `ANDROID_KEYSTORE_BASE64` | the keystore file, base64-encoded |
| `ANDROID_KEYSTORE_PASSWORD` | the keystore password |
| `ANDROID_KEY_ALIAS` | the key alias |
| `ANDROID_KEY_PASSWORD` | the key password |

To create the key (once, then keep the `.jks` file and its passwords safe: losing them means players must reinstall):

```
keytool -genkeypair -v -keystore crusader-release.jks -alias crusader -keyalg RSA -keysize 4096 -validity 36500
base64 -w0 crusader-release.jks     # value of ANDROID_KEYSTORE_BASE64
```

Without `ANDROID_KEYSTORE_BASE64` the release still builds, but its APK is signed with the runner's throwaway debug key (a warning shows in the workflow run).

Pushes to `master` and pull requests are checked by [`.github/workflows/ci.yml`](../.github/workflows/ci.yml): commit messages (commitlint) and a build with the tests on Linux and Windows. Pushes to `master` also trigger the release workflow, which analyses the commits and builds and tests the binaries when a release is due.

There is nothing to do by hand: to publish a version, merge or push a `fix:` or `feat:` commit.
