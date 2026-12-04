#!/usr/bin/env bash
set -euo pipefail
if [[ $# != 2 ]]; then
  echo "Usage: $0 MBEDTLS_SOURCE MBEDTLS_BUILD" >&2
  exit 2
fi
mbedtls_source="$(cd "$1" && pwd)"
mbedtls_build="$(cd "$2" && pwd)"
cd "$(dirname "$0")/.."
tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT
openssl req -x509 -newkey rsa:2048 -nodes -days 1 -subj '/CN=controlled-peer' \
  -keyout "$tmp/key.pem" -out "$tmp/cert.pem" >"$tmp/openssl.log" 2>&1
pin="$(openssl x509 -in "$tmp/cert.pem" -outform DER | openssl dgst -sha256 -r | cut -d' ' -f1)"
c++ -std=c++17 ${CXXFLAGS:--O2} -Wall -Wextra -Werror -pedantic \
  -DUSE_FOXESS_CLOUD_RELAY -Itests/stubs -Icomponents/foxess_gateway -I"$mbedtls_source/include" \
  components/foxess_gateway/foxess_cloud_tls.cpp tests/test_cloud_tls.cpp \
  "$mbedtls_build/library/libmbedtls.a" "$mbedtls_build/library/libmbedx509.a" \
  "$mbedtls_build/library/libmbedcrypto.a" -o "$tmp/tls"
"$tmp/tls" "$tmp/cert.pem" "$tmp/key.pem" "$pin"
echo "PASS: pinned cloud TLS"
