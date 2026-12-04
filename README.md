# FoxESS Gateway for ESPHome

A FoxESS gateway for ESPHome and Home Assistant. An ESP32-S3 development
board hosts an isolated Wi-Fi access point for the inverters and joins your
home Wi-Fi for the native ESPHome API, MQTT and OTA. The gateway decodes
telemetry locally and can optionally relay the inverter session to FoxCloud.

For a new Home Assistant monitoring installation, an ESP32-S3 board is a
lower-cost hardware option. Use the
[Raspberry Pi gateway](https://github.com/040medien/foxess_local_gateway)
when you need built-in Bluetooth provisioning or direct local M1 power-limit
control.

## Hardware status

| Hardware | Verification |
| --- | --- |
| ESP32-S3 DevKitC-1 | Tested with two M1-800-E inverters, including concurrent local telemetry and FoxCloud relay. |
| ESP32-C3 | Relay-enabled firmware compiled for ESP32-C3-DevKitM-1. Hardware validation is pending. Use an ESP32-S3 for a new installation today. |
| Q1 microinverters | Decoder fixtures and ESPHome configuration verified. Physical Q1 testing is pending. |

For an ESP32-C3 hardware trial, use the board ID for your exact board and
leave the optional S3 activity LED disabled. Start with one inverter, then
test two with MQTT, the native API and DNS active. Check local and relay
telemetry, OTA, reconnects after a Wi-Fi interruption, and minimum free
internal heap before treating the C3 as a replacement for the S3.

## Implementation and validation status

Implemented:

- Existing isolated AP at `8.209.116.72`, AP-only DNS and DHCP DNS advertisement.
- Bounded 4,096-byte stream parser, both frame families, CRC16/Modbus validation,
  fragmented/coalesced reads and corrupt-stream resynchronization.
- Per-connection three-step local registration/bootstrap ACK state machine.
- M1/Q1 238-byte telemetry: signed AC/export power and temperature, voltage,
  current, frequency, PV1–PV4, word-swapped energy, sequence and operating state.
  All 119 raw words are retained for diagnostics. Python rounding is preserved.
- Model, family, firmware, hardware revision, mesh root/follower and root serial extraction.
  The hardware revision comes from the inverter heartbeat and appears as `module`
  in MQTT state and as the hardware version in Home Assistant.
- M1 AC fault FIFO decoding and manual fault-name table. Q1 and unidentified
  models are **not** interpreted using the M1 fault layout.
- Thread-safe bounded structured-event queue, telemetry coalescing and a
  main-loop-only device registry keyed by serial, never source IP. Metadata is
  coalesced, four queue slots are reserved for lifecycle events, and workers never
  retry enqueue operations. A separate four-session live table ensures notification
  overflow cannot leave stale connection membership.
- Independent TLS sessions, partial-write handling and 15-second write deadline.
  TCP keepalive detects silent peers (60-second idle, 10-second interval, three
  probes); sockets are rejected if keepalive cannot be configured. Session teardown
  releases worker context before FreeRTOS task deletion.
- Configurable telemetry staleness, separate from optional TCP idle closure.
- Opt-in FoxCloud passthrough with a boot-on Home Assistant switch, certificate
  pinning and automatic local fallback.

- Explicit serial-bound ESPHome sensor, binary sensor and text sensor platforms,
  including multi-inverter sub-devices and eight gateway diagnostic entities.

Gateway-originated power-limit writes, BLE provisioning and firmware update tooling
remain outside this implementation. FoxCloud commands and firmware traffic can use
the relay while it is connected.

### Validation gates

- [x] Native DNS/protocol/session/telemetry/fault/registry tests pass, including
  Python-generated ACK and telemetry vectors, review regressions and host TCP
  keepalive option checks; ASan/UBSan runs pass.
- [x] ESPHome 2026.11.0 schemas and C++ code generation validated for all three examples.
- [x] ESP32-S3 firmware builds with ESPHome 2026.11.0 (ESP-IDF), including the optional clock.
- [x] Production entity-manager tests compile the real C++ implementation with mock entity IO;
  all 21 numeric fields are checked against the Python-generated fixtures.
- [x] Two physical M1-800-E inverters completed bootstrap.
- [x] Both physical inverters sent valid 238-byte telemetry.
- [x] Live measurements agree with the Python gateway (manual validation).
- [x] Two physical inverter sessions coexist and publish distinct MQTT telemetry.
- [x] Home Assistant exposes readings and telemetry availability for both inverters.
- [x] Both M1-800-E units relayed concurrently and published fresh local MQTT telemetry.
- [x] FoxCloud reporting was confirmed by the operator after deployment.
- [x] Recovery after inverter and Wi-Fi restarts (manual validation).
- [x] Extended test showed stable heap and no watchdog resets (manual validation).
- [x] Packet capture verified local-only operation (manual validation with relay disabled).

The physical checks above used two M1-800-E units. Q1 validation currently
covers the Python reference fixtures and ESPHome example configuration.

## Prepare and flash

Requirements: ESP32-S3 development board (PSRAM recommended), ESPHome
**2026.11.0 or newer**, home 2.4 GHz Wi-Fi, Python and OpenSSL. Use a board ID,
PSRAM and partition configuration appropriate to your actual hardware.

```sh
cp secrets.example.yaml secrets.yaml
# Edit Wi-Fi credentials, AP password, API encryption key and OTA password.
# Generate an API key: openssl rand -base64 32
# Generate an OTA password: openssl rand -hex 24
./tools/generate_cert.sh
./tests/run_host_tests.sh
esphome config foxess-gateway.yaml
esphome run foxess-gateway.yaml
```

Never publish `secrets.yaml`, `certs/*.key` or the generated
`components/foxess_gateway/foxess_certificates.h`: the latter embeds a private key
in firmware. Keep the inverter SSID restricted to trusted devices.

Provision the inverter onto `FoxESS-Local` using the FoxCloud app or the
[Raspberry Pi project's Bluetooth provisioning tool](https://github.com/040medien/foxess_local_gateway#connect-an-inverter).
For a migration using the existing inverter SSID and password, shut down the
Pi gateway before starting the ESP32 gateway. Keep the existing MQTT topic
prefix to use the same Home Assistant MQTT entities. Check that the inverters
reconnect and publish fresh data after the change. Metadata can arrive after telemetry; the last payload is
re-decoded when the model becomes known.

## Configuration and networking

`foxess-gateway.yaml` is the runnable example. The local external component
requires no custom Home Assistant integration.

```yaml
foxess_gateway:
  listen_address: 8.209.116.72
  port: 14431
  max_connections: 2
  telemetry_timeout: 300  # Seconds; range 1–86400
  idle_timeout: 0         # Seconds; 0 disables, otherwise 1–86400
  dns:
    enabled: true
    domains:
      - foxesscloud.com
      - '*.foxesscloud.com'
```

The listen address must match `wifi.ap.manual_ip.static_ip`. Keep
`wifi.ap.ap_mode: always_on`; **do not enable `captive_portal:`**, which also binds
UDP/53. The gateway defaults to local bootstrap. ESPHome API/OTA are
reachable through the home Wi-Fi STA address. AP and STA share one radio/channel.

`8.209.116.72` is a **public address impersonated only on an isolated SSID**.
Never bridge this subnet onto your LAN or enable WISP/NAT without redesigning
routing. Direct connections to other hard-coded cloud addresses are not redirected.
The design depends on inverter firmware accepting a self-signed certificate;
this can vary across models/firmware.

The component advertises the AP address via DHCP option 6, reapplying it on AP
restart. Existing clients may need to renew their lease. ESPHome's DHCP pool for
this `/24` configuration is `8.209.116.171`–`8.209.116.181` as of 2026.11.0.

From a laptop connected only to the inverter AP (disable VPN/competing routes):

```sh
dig @8.209.116.72 foxesscloud.com A +time=2 +tries=1
dig @8.209.116.72 foxesscloud.com A +noedns +time=2 +tries=1
openssl s_client -connect 8.209.116.72:14431 -tls1_2 \
  -cipher ECDHE-RSA-AES128-GCM-SHA256 -brief
```

Both DNS variants should answer with the AP IP. Unknown domains receive NXDOMAIN;
AAAA queries for configured names receive NOERROR without records. TLS uses a
locally generated self-signed RSA certificate (`CN=monitor`). A laptop TLS probe
alone does not validate inverter bootstrap or telemetry.

## State, concurrency and diagnostics

Each TLS worker owns its mbedTLS context, parser and session; no other task reads
or writes that context. Structured snapshots cross a mutex-protected 12-event
queue. Superseded telemetry is coalesced; telemetry may be evicted under load.
No event waits for queue space: metadata and telemetry snapshots coalesce, and
ordinary events cannot occupy the four reserved lifecycle slots. Overflow evicts
ordinary notifications first; an extreme reconnect storm can also evict lifecycle
notifications, with actual losses counted once. The independent live-session table
is reconciled in the main loop so notification loss cannot leave stale sessions.
Main-loop processing keeps a registry of up to 16 serials and tracks multiple
connections for each serial separately. Retained measurements survive reconnects
and are marked stale independently of TCP state. The newest reporting session
owns updates while it remains live. After that owner disconnects, a remaining
live session can reclaim ownership with its next update. Disconnect notifications
leave inverter snapshots intact. Partial
metadata updates retain known fields. Ownership assumes session IDs do not wrap
within one boot (more than four billion successful TLS handshakes).
`FoxessGateway::registry()` is the read-only main-loop integration point for
Phase 3; there are no ESPHome entity updates from worker tasks.

Start with two sessions; the schema allows at most four. Check free heap before
increasing this: every worker uses a 16 KB stack plus TLS/session buffers.
TCP idle closure defaults to disabled to avoid disrupting healthy nighttime
connections. Staleness defaults to 300 seconds. Fault timestamps and last telemetry
timestamps use monotonic milliseconds since boot internally, not wall-clock dates.
The optional entity-manager time source resolves fault timestamps to UTC for display.

Normal logs show registration/bootstrap, metadata, faults and compact telemetry.
DEBUG diagnostics report active sessions, registrations, accepted frames, CRC
failures, queue rejections and free heap every minute. Raw packet hex dumps are
not emitted (serials still appear in normal logs).

## ESP32 activity LED

To enable the onboard RGB LED, uncomment the `light:` and
`foxess_gateway.activity_led:` blocks in `foxess-gateway.yaml`. Select the
pin for your board. Espressif's ESP32-S3-DevKitC-1 uses GPIO48 on the original
revision and GPIO38 on v1.1. Set `light_id` to the ID of an RGB light.

The LED stays off while idle. It flashes green for a valid FoxESS frame and
red for a rejected frame (bad CRC, malformed framing, or a partial frame that
times out). Both colors use `flash_time` (250 ms by default). Pending errors
take priority over pending valid frames, and excess flashes are dropped during
sustained bursts. The LED does not block frame processing.

## Automatic Home Assistant discovery over MQTT

Enable the commented `mqtt:` and `foxess_gateway.mqtt_discovery:` blocks in
`foxess-gateway.yaml` and add broker credentials from `secrets.example.yaml`.
Home Assistant needs its MQTT integration connected to that broker. Each
inverter appears when it registers with the ESP32, without listing its serial
in ESPHome. Its readings become available after the first valid telemetry frame.

The read-only MQTT interface follows
[foxess_local_gateway](https://github.com/040medien/foxess_local_gateway) with its
default non-debug topics, discovery payloads, entity IDs and retained state.
Inverter devices additionally carry `via_device: foxess_local_gateway`, which
links them to the MQTT gateway device. The ESPHome integration continues to
provide native gateway diagnostics.

When replacing the Python publisher, use the same broker and topic prefixes.
Stop the old publisher before starting this one so they do not both update the
same retained topics. Inverter power-limit commands are outside the ESPHome
gateway's read-only telemetry interface. Retained discovery from the Python
gateway can leave its old power-limit controls visible in Home Assistant after
migration. Their displayed state can be historical.

The discovery block accepts `discovery_prefix` (default `homeassistant`),
`topic_prefix` (default `foxess_m1`), `retain` (default `true`),
`expire_after` (default 300 seconds, zero omits it) and `device_names` (an
optional serial-to-name map). If you change the topic prefix, use the same value
in the top-level `mqtt:` block so its birth, last-will and shutdown messages use
the same gateway status topic. Per-inverter availability uses the gateway's
`telemetry_timeout`. Set `foxess_gateway.time_id` to include M1 fault timestamps.

To check MQTT payload compatibility against the Python gateway, run
`python3 tests/test_mqtt_reference_parity.py /path/to/reference /path/to/ArduinoJson/src`.
The MQTT-enabled ESP-IDF build downloads ArduinoJson under
`managed_components/bblanchon__arduinojson/src` in its build directory.

## Home Assistant entities

Use `examples/m1.yaml`, `examples/q1.yaml` or `examples/multiple_inverters.yaml`.
Generate certificates once with `tools/generate_cert.sh`. Copy `secrets.example.yaml`
to `examples/secrets.yaml` (gitignored) and set Wi-Fi/AP credentials. Each example
loads `../components` as local external components, enables the ESPHome API,
and keeps the inverter AP on. Add API encryption/OTA credentials as in the root
`foxess-gateway.yaml` before deployment on an untrusted network.

- All entities use `platform: foxess_gateway`. `gateway_id` refers to the
  **gateway**, not a separately declared manager; it can be omitted with a single
  gateway. Inverter entities require `serial`. Diagnostic-only entries do not.
- `esphome.devices` defines each inverter sub-device. Bind its entities with
  `device_id`; leave that unset on gateway diagnostics.
- Unknown, disconnected or timed-out numerical readings are published as NaN,
  never synthetic zeros. `connected` reports whether a TLS session is live,
  and `telemetry_fresh` also requires a recent reading. `running` and
  `fault_active` are invalidated when telemetry is unavailable.
  Unsupported PV channels and Q1 fault interpretation remain unknown.
- The registry retains previous readings internally across reconnects. Fresh
  data resumes normal publication. Identity, mesh metadata and last M1 fault
  history persist independently of measurement availability; a root role clears
  the previous mesh parent. Values are published only when their state changes.
- Optional `last_fault_timestamp` is UTC ISO-8601 **text**, not an HA timestamp
  device class. Set `foxess_gateway.time_id` to an ESPHome time source to resolve
  the monotonic fault time to UTC after synchronization. Without a valid clock,
  it stays empty; fault codes/messages still work. See the M1 example.
- Gateway diagnostics: active sessions, total registrations, decoded frames,
  CRC errors, dropped events, free heap, TLS readiness and DNS readiness.
  Numerical diagnostics are sampled every ten seconds, publishing on change;
  readiness transitions publish immediately. Event counters use `total_increasing`
  without a unit, free heap uses bytes, and session count uses `measurement`.
  Counters/readiness are diagnostic and disabled by default except session count
  and free heap. They remain usable with no inverter connected.

Native ESPHome API entities do not have MQTT's per-inverter discovery availability
block. The port represents missing measurements as unknown values and explicit
connectivity/freshness sensors rather than leaving stale readings looking live.
Live publication from the serial-bound ESPHome examples still needs hardware validation.

## FoxCloud relay

Enable the relay under the existing gateway block:

```yaml
foxess_gateway:
  cloud_relay:
    enabled: true
```

With the native ESPHome API connected to Home Assistant, **FoxESS Cloud Relay**
starts on at each boot. Turning it off closes active relay sessions and the
inverters reconnect for local bootstrap. Inverters already in local fallback
can stay connected. Turning the switch on reconnects local sessions so they
can try FoxCloud. Switching off can interrupt a firmware transfer.

**FoxESS Cloud Relay Status** shows the actual mode for each registered inverter.
For an inverter sub-device, add `relay_mode` to its serial-bound FoxESS text
sensor platform. The values are **Relaying**, **Local**, **Local fallback**, and
**No established session**.

The gateway connects to `8.209.116.72:14431` through the home Wi-Fi STA within
a five-second setup window. It forwards both directions after verifying the
upstream certificate. If setup fails, the inverter can register locally on the
existing connection. The gateway retries after five minutes plus up to 30 seconds
of jitter, and defers overdue attempts while home Wi-Fi is down.

The bundled FoxCloud leaf certificate was valid through 21 May 2124 when
checked on 4 December 2026. Updates are needed only when FoxCloud presents a
different certificate. To stage a rotation, set `next_certificate_sha256` to
the independently verified SHA-256 of the replacement leaf's DER bytes. After
rotation, put that pin in `certificate_sha256` and remove the next pin. An
unexpected certificate sends the session to local fallback.

Each active relay adds one socket, one TLS context and two 2 KiB forwarding
buffers. Relay builds budget at least 16 lwIP sockets by default. An explicit
`esp32.framework.sdkconfig_options.CONFIG_LWIP_MAX_SOCKETS` setting takes
precedence. The ESP32-S3 recorded about 134 KiB of minimum free internal heap
during the initial two-inverter bring-up with MQTT, the native API and DNS
enabled.

## Native regression tests and reference fixtures

```sh
./tests/run_host_tests.sh
CXXFLAGS='-O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer' \
  ./tests/run_host_tests.sh
```

Fixtures are checked in; native tests require no network or Python packages.
The entity manager is built both with and without optional clock support; stubs
replace only ESPHome entity/clock IO, not publication decisions. The DNS suite
also honors `CXXFLAGS`, so sanitizer runs cover the regular native suites.
To test pin verification with a controlled TLS peer, build mbedTLS 3.x as
static libraries and run:

```sh
tests/run_cloud_tls_test.sh /path/to/mbedtls /path/to/mbedtls-build
```

With ESPHome 2026.11.0 installed, validate schemas and code generation using
isolated copies with dummy secrets:

```sh
python3 tests/test_esphome_config.py
# Verify the committed fixtures still match your working Python checkout:
python3 tests/test_reference_parity.py /path/to/inverter
```

Regenerate from an explicit reference checkout:

```sh
python3 tools/generate_test_vectors.py /path/to/foxess_local_gateway
```

Protocol, bootstrap, telemetry and fault logic are ported from
[040medien/foxess_local_gateway](https://github.com/040medien/foxess_local_gateway),
reference commit `01ca2b3d8b8bf629521c3a52cd394371213c895e` (GPLv3; see
`LICENSE.md`). The fixture JSON records the reference revision and full decoded
Python outputs; native tests compare ACK bytes and all measurement fields.
The C++ parser deliberately rejects invalid CRCs and preserves split start
markers, unlike the Python extractor which can return invalid-CRC frames or
clear a trailing partial marker. Incomplete frames expire after 15 seconds without
receive progress. At expiry the parser first searches buffered bytes for a complete,
CRC-valid frame; otherwise it discards the stalled candidate. TLS workers check
expiry even during idle reads. Legitimate large frames can be fragmented as long
as each fragment makes progress within that interval; embedded frame-like bytes
are not used for eager resynchronization.

Core files are `foxess_protocol.*`, `foxess_session.*`, `foxess_telemetry.*`,
`foxess_faults.*`, `foxess_events.h` and `foxess_event_queue.*` under
`components/foxess_gateway/`. The STA-bound relay transport lives in `foxess_cloud_transport.cpp` and
uses the isolated listener and the upstream certificate pin independently.
