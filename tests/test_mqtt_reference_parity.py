"""Compare the C++ MQTT publisher with the Python gateway using ArduinoJson.

Usage: python3 tests/test_mqtt_reference_parity.py REFERENCE_CHECKOUT ARDUINOJSON_SRC
"""
import json
import pathlib
import subprocess
import sys
import tempfile


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    sys.path.insert(0, str(pathlib.Path(sys.argv[1]).resolve()))
    from foxess_local_cloud.config import MqttConfig
    from foxess_local_cloud.mqtt import MqttPublisher
    from foxess_local_cloud.telemetry import decode_telemetry

    root = pathlib.Path(__file__).resolve().parents[1]
    arduino = pathlib.Path(sys.argv[2]).resolve()
    component = root / 'components/foxess_gateway'
    fixtures = json.loads((root / 'tests/fixtures/telemetry.json').read_text())['cases']
    with tempfile.TemporaryDirectory() as tmp:
        tmp = pathlib.Path(tmp)
        for file, content in {
            'esphome/core/defines.h': '',
            'esphome/components/json/json_util.h': '''
    #include <ArduinoJson.h>
    #include <functional>
    #include <string>
    namespace esphome::json {
    using json_build_t = std::function<void(JsonObject)>;
    inline std::string build_json(const json_build_t &build) {
      JsonDocument doc;
      build(doc.to<JsonObject>());
      std::string payload;
      serializeJson(doc, payload);
      return payload;
    }
    }
    ''',
            'esphome/components/mqtt/mqtt_client.h': '''
    #include <string>
    #include <ArduinoJson.h>
    #include <iostream>
    namespace esphome::mqtt {
    struct Client {
      bool connected{true};
      bool is_connected() const { return connected; }
      bool publish(const std::string &topic, const std::string &payload, unsigned qos, bool retain) {
        return publish(topic, payload.data(), payload.size(), qos, retain);
      }
      bool publish(const std::string &topic, const char *payload, size_t size, unsigned, bool retain) {
        JsonDocument message;
        message["topic"] = topic;
        message["payload"] = std::string(payload, size);
        message["retain"] = retain;
        std::string output;
        serializeJson(message, output);
        std::cout << output << '\\n';
        return true;
      }
    };
    inline Client client;
    inline Client *global_mqtt_client = &client;
    }
    ''',
            'main.cpp': '''
    #include "foxess_mqtt_discovery.h"
    #include "esphome/components/mqtt/mqtt_client.h"
    #include <cassert>
    using namespace esphome::foxess_gateway;

    int main(int, char **argv) {
      std::string data(argv[2]);
      std::vector<uint8_t> bytes;
      for (size_t index = 0; index < data.size(); index += 2)
        bytes.push_back(std::stoi(data.substr(index, 2), nullptr, 16));
      FoxessMqttDiscovery discovery;
      discovery.configure("foxess_m1", "homeassistant", true, 300);
      InverterRegistry registry;
      registry.reconcile_sessions({{1, "SERIAL"}});
      InverterSnapshot inverter;
      inverter.serial = "SERIAL";
      registry.apply({EventType::REGISTERED, 1, 1000, inverter});
      discovery.update(registry, 1000);
      std::cout << "TELEMETRY\\n";
      inverter.model = argv[1];
      inverter.firmware = "1.84";
      inverter.module = "M1V184";
      inverter.mesh_role = "root";
      inverter.has_telemetry = true;
      inverter.last_telemetry_ms = 2000;
      assert(decode_telemetry(bytes.data(), bytes.size(), inverter.model, inverter.telemetry));
      registry.apply({EventType::TELEMETRY, 1, 2000, inverter});
      registry.update_staleness(2000, 300000);
      discovery.update(registry, 2000);
      std::cout << "STALE\\n";
      registry.update_staleness(302000, 300000);
      discovery.update(registry, 302000);
      std::cout << "RECONNECT\\n";
      esphome::mqtt::client.connected = false;
      discovery.update(registry, 303000);
      esphome::mqtt::client.connected = true;
      discovery.update(registry, 304000);
    }
    ''',
        }.items():
            path = tmp / file
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(content)
        exe = tmp / 'test'
        subprocess.run(['c++', '-std=c++17', '-Wall', '-Wextra', '-DUSE_FOXESS_MQTT_DISCOVERY',
                        '-I', str(tmp), '-I', str(arduino), '-I', str(component),
                        str(tmp/'main.cpp'), *(str(component / ('foxess_' + name + '.cpp'))
                           for name in ['mqtt_discovery', 'telemetry', 'faults', 'event_queue']),
                        '-o', str(exe)], check=True)

        def messages(output):
            return {x['topic']: (x['payload'], x['retain']) for x in map(json.loads, output.splitlines())}

        class Client:
            def __init__(self):
                self.messages = {}

            def publish(self, topic, payload, retain):
                self.messages[topic] = (payload, retain)

        for fixture in fixtures:
            actual = subprocess.check_output([exe, fixture['model'], fixture['payload']], text=True)
            registration, actual = actual.split('TELEMETRY\n')
            actual, stale = actual.split('STALE\n')
            stale, reconnected = stale.split('RECONNECT\n')
            assert messages(registration)['foxess_m1/SERIAL/availability'] == ('offline', True)
            assert 'foxess_m1/SERIAL/state' not in messages(registration)
            assert messages(stale) == {'foxess_m1/SERIAL/availability': ('offline', True)}, stale
            assert messages(reconnected)['foxess_m1/SERIAL/availability'] == ('offline', True)
            actual = messages(registration + actual)

            publisher = MqttPublisher(MqttConfig(host='test'), {})
            publisher.client = Client()
            publisher._publish_gateway_discovery()
            publisher.publish(decode_telemetry(bytes.fromhex(fixture['payload']), 'SERIAL', fixture['model'],
                                              '1.84', 'M1V184', mesh_role='root'))
            expected = publisher.client.messages
            assert actual.keys() == expected.keys(), (actual.keys() - expected.keys(), expected.keys() - actual.keys())
            for topic, (want, retain) in expected.items():
                got, actual_retain = actual[topic]
                assert actual_retain == retain, topic
                if want.startswith('{'):
                    want, got = json.loads(want), json.loads(got)
                    if topic.endswith('/config') and '/foxess_SERIAL/' in topic:
                        assert got['device'].pop('via_device') == 'foxess_local_gateway'
                assert got == want, (topic, got, want)
        print(f'PASS: {len(fixtures)} reference cases, including discovery, state, scalar topics, retained flags and stale/reconnect behavior')


if __name__ == "__main__":
    main()
