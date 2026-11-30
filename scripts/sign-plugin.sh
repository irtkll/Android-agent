#!/usr/bin/env bash
# Sign an Android dynamic plugin with the app signing key.
#
# Usage:
#   scripts/sign-plugin.sh path/to/libplugin.so
#
# Environment overrides:
#   AGENT_PLUGIN_KEYSTORE  default .toolchains/debug.keystore
#   AGENT_PLUGIN_STOREPASS default android
#   AGENT_PLUGIN_ALIAS     default androiddebugkey
#   AGENT_PLUGIN_KEYPASS   default same as storepass
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
PLUGIN="${1:?usage: sign-plugin.sh path/to/libplugin.so}"
if [[ ! -f "$PLUGIN" ]]; then
    echo "plugin not found: $PLUGIN" >&2
    exit 1
fi
KEYSTORE="${AGENT_PLUGIN_KEYSTORE:-$ROOT/.toolchains/debug.keystore}"
STOREPASS="${AGENT_PLUGIN_STOREPASS:-android}"
ALIAS="${AGENT_PLUGIN_ALIAS:-androiddebugkey}"
KEYPASS="${AGENT_PLUGIN_KEYPASS:-$STOREPASS}"

KEYTOOL="$ROOT/.toolchains/jdk-21/bin/keytool"
if [[ ! -x "$KEYTOOL" ]]; then
    KEYTOOL="keytool"
fi

TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
"$KEYTOOL" -importkeystore \
    -srckeystore "$KEYSTORE" \
    -srcstorepass "$STOREPASS" \
    -srcalias "$ALIAS" \
    -destkeystore "$TMP/key.p12" \
    -deststoretype PKCS12 \
    -deststorepass "$KEYPASS" \
    -destkeypass "$KEYPASS" \
    -noprompt >/dev/null 2>&1
openssl pkcs12 -in "$TMP/key.p12" -nocerts -nodes \
    -passin "pass:$KEYPASS" -out "$TMP/key.pem" >/dev/null 2>&1
openssl dgst -sha256 -sign "$TMP/key.pem" -out "$TMP/sig.bin" "$PLUGIN"
base64 -w0 "$TMP/sig.bin" > "$PLUGIN.sig"
echo "signed: $PLUGIN.sig"
