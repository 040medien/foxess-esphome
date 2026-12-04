#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
OUTPUT="$(mktemp /tmp/foxess-dns-test.XXXXXX)"
trap 'rm -f "$OUTPUT"' EXIT
c++ -std=c++17 ${CXXFLAGS:--O2} -Wall -Wextra -Werror -pedantic \
  -Icomponents/foxess_gateway \
  components/foxess_gateway/foxess_dns_packet.cpp \
  tests/test_dns.cpp -o "$OUTPUT"
"$OUTPUT"
for TEST in protocol session telemetry faults gateway entities tcp_keepalive relay; do
  EXTRA=()
  if [[ "$TEST" == entities ]]; then
    EXTRA=(-Itests/stubs components/foxess_gateway/foxess_entity_manager.cpp)
  elif [[ "$TEST" == relay ]]; then
    EXTRA=(components/foxess_gateway/foxess_relay.cpp)
  fi
  c++ -std=c++17 ${CXXFLAGS:--O2} -Wall -Wextra -Werror -pedantic -pthread \
    "${EXTRA[@]}" -Icomponents/foxess_gateway \
    components/foxess_gateway/foxess_protocol.cpp \
    components/foxess_gateway/foxess_session.cpp \
    components/foxess_gateway/foxess_telemetry.cpp \
    components/foxess_gateway/foxess_faults.cpp \
    components/foxess_gateway/foxess_event_queue.cpp \
    "tests/test_${TEST}.cpp" -o "$OUTPUT"
  "$OUTPUT"
  echo "PASS: $TEST"
done
# Exercise the optional wall-clock integration too, using the same production TU.
c++ -std=c++17 ${CXXFLAGS:--O2} -Wall -Wextra -Werror -pedantic -pthread \
  -DUSE_TIME -Itests/stubs -Icomponents/foxess_gateway \
  components/foxess_gateway/foxess_entity_manager.cpp \
  components/foxess_gateway/foxess_event_queue.cpp \
  components/foxess_gateway/foxess_telemetry.cpp \
  components/foxess_gateway/foxess_faults.cpp \
  tests/test_entities.cpp -o "$OUTPUT"
"$OUTPUT"
echo "PASS: entities (with wall clock)"
