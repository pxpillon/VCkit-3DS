# APK signing

Android only installs an update over an app signed with the **same key**. VCkit's key is kept as
GitHub Actions secrets, never in the repo. GitHub builds and signs every APK
(`.github/workflows/android.yml`) and publishes it under **Releases**.

Key fingerprint (SHA-256), checked by the workflow on every build:
`7aeee8cca5573bfc6fea218be1f3b7a64c0080e82434813c35412a1b86d767d6`

## One-time setup (repo owner)

GitHub → this repo → **Settings → Secrets and variables → Actions → New repository secret**. Add four:

| Name | Value |
|---|---|
| `KEYSTORE_BASE64` | the whole contents of `vckit-keystore-base64.txt` (sent separately, not in the repo) |
| `KEYSTORE_PASSWORD` | sent separately |
| `KEY_ALIAS` | sent separately |
| `KEY_PASSWORD` | sent separately |

Then **Actions → Android APK → Run workflow** (or push a change under `app/`).

## Keep a backup

Keep `vckit.jks` somewhere safe outside GitHub (e.g. cloud drive). If the key is lost, the next VCkit has to be
installed fresh (uninstall first), which deletes the app's built CIAs.

## Releasing

Bump `version:` in `app/pubspec.yaml`. Each version becomes its own release (`v0.4.0`, ...).
