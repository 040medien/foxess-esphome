#!/usr/bin/env bash
# Generate a fresh self-signed FoxESS-compatible RSA certificate and embed it
# into a C++ header. Never commit this file: it contains the private key.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CERT_DIR="$ROOT/certs"
TARGET="$ROOT/components/foxess_gateway/foxess_certificates.h"
mkdir -p "$CERT_DIR"
CERT="$CERT_DIR/foxess-server.crt"
KEY="$CERT_DIR/foxess-server.key"
if [[ -e "$CERT" || -e "$KEY" || -e "$TARGET" ]]; then
  echo 'Existing certificate/key/header detected. Remove the old files intentionally before regenerating.' >&2
  exit 1
fi
umask 077
openssl req -x509 -newkey rsa:2048 -sha256 -nodes -days 3650 \
  -keyout "$KEY" -out "$CERT" \
  -subj '/C=CN/ST=JiangSu/L=Wuxi/O=FoxESS/CN=monitor' \
  -addext 'subjectAltName=IP:8.209.116.72,DNS:foxesscloud.com,DNS:*.foxesscloud.com' \
  >/dev/null 2>&1
python3 - "$CERT" "$KEY" "$TARGET" <<'PY'
from pathlib import Path
import sys
cert, key, output = (Path(a) for a in sys.argv[1:])
# Explicit C++ string escaping avoids raw-string sentinel collision.
def literal(s: str) -> str:
    return '"' + s.replace('\\', '\\\\').replace('"', '\\"').replace('\n', '\\n"\n"') + '"'
output.write_text(
    '#pragma once\n// Generated locally by tools/generate_cert.sh. PRIVATE KEY: DO NOT COMMIT.\n'
    'namespace esphome::foxess_gateway {\n'
    'inline constexpr char FOXESS_CERT_PEM[] = ' + literal(cert.read_text()) + ';\n'
    'inline constexpr char FOXESS_KEY_PEM[] = ' + literal(key.read_text()) + ';\n'
    '}\n'
)
PY
chmod 600 "$CERT" "$KEY" "$TARGET"
echo "Created $TARGET (contains private key; excluded by .gitignore)"
echo "Subject: $(openssl x509 -in "$CERT" -noout -subject)"
