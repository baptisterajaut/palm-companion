#!/bin/bash
# Creates the Android release key, once: stores it in the GitHub secrets (CI signs releases with it) and in
# ~/.gradle/gradle.properties (local builds sign with it too, so both install over each other).
# Run it yourself, from the repository, logged in with gh: the password never leaves your terminal.
#   ci/make-release-key.sh [keystore path]   (default ~/.android/palm-companion-release.jks)
# Back up the keystore and its password: without them, an update means uninstalling the app first.
set -euo pipefail

ks="${1:-$HOME/.android/palm-companion-release.jks}"
props="$HOME/.gradle/gradle.properties"
[ -e "$ks" ] && { echo "$ks already exists, not overwriting it" >&2; exit 1; }
grep -qs '^pcStoreFile=' "$props" && { echo "$props already has pcStoreFile" >&2; exit 1; }
repo="$(gh repo view --json nameWithOwner -q .nameWithOwner)"

read -rsp "New keystore password (6+ characters): " PC_PW; echo
read -rsp "Again: " again; echo
[ "$PC_PW" = "$again" ] || { echo "passwords differ" >&2; exit 1; }
export PC_PW

mkdir -p "$(dirname "$ks")" "$(dirname "$props")"
keytool -genkeypair -keystore "$ks" -storetype PKCS12 -storepass:env PC_PW -alias palm-companion \
	-keyalg RSA -keysize 4096 -validity 36500 -dname "CN=Palm Companion"
chmod 600 "$ks"

base64 -w0 "$ks" | gh secret set ANDROID_KEYSTORE_B64 --repo "$repo"
printf %s "$PC_PW" | gh secret set ANDROID_KEYSTORE_PASSWORD --repo "$repo"

touch "$props"; chmod 600 "$props"
printf 'pcStoreFile=%s\npcStorePassword=%s\n' "$ks" "$PC_PW" >>"$props"

echo "Done: secrets set on $repo, $props updated. Back up $ks and its password."
