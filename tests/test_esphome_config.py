"""ESPHome schema/codegen regressions. Run with Python that has ESPHome installed.

Temporary copies use dummy secrets; no local credentials or generated private
keys are read, overwritten or added to the repository.
"""
import importlib
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


class ESPHomeConfigTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix="foxess-config-")
        self.root = Path(self.temp.name)
        shutil.copytree(ROOT / "examples", self.root / "examples")
        (self.root / "components").symlink_to(ROOT / "components", target_is_directory=True)
        shutil.copy2(ROOT / "foxess-gateway.yaml", self.root / "foxess-gateway.yaml")
        (self.root / "secrets.yaml").write_text(
            'wifi_ssid: "test-network"\nwifi_password: "test-password"\n'
            'foxess_ap_password: "test-ap-password"\nota_password: "test-ota-password"\n'
            'api_encryption_key: "AQIDBAUGBwgJCgsMDQ4PEBESExQVFhcYGRobHB0eHyA="\n'
        )
        (self.root / "examples" / "secrets.yaml").write_text(
            'wifi_ssid: "test-network"\nwifi_password: "test-password"\n'
            'foxess_ap_password: "test-ap-password"\n'
        )

    def tearDown(self):
        self.temp.cleanup()

    def run_esphome(self, name, *command, success=True):
        result = subprocess.run([sys.executable, "-m", "esphome", *command,
                                 str(self.root / "examples" / name)],
                                text=True, capture_output=True)
        if success:
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        else:
            self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
        return result

    def test_examples_and_codegen(self):
        for name in ("m1.yaml", "q1.yaml", "multiple_inverters.yaml"):
            with self.subTest(name=name):
                self.run_esphome(name, "config")
                self.run_esphome(name, "compile", "--only-generate")
                source = (self.root / "examples/.esphome/build/foxess-gateway/src/main.cpp").read_text()
                self.assertIn('get_entity_manager().set_sensor_field(', source)
                self.assertIn('get_entity_manager().add_diagnostic_sensor("free_heap"', source)
                self.assertIn('get_entity_manager().add_diagnostic_binary_sensor("tls_ready"', source)
                self.assertNotIn("get_instance()", source)
                self.assertNotIn("new foxess_gateway::FoxessEntityManager", source)
                if name == "m1.yaml":
                    self.assertIn("set_time_source(", source)

    def test_gateway_only_config(self):
        # Diagnostics must work with no inverter entities, no sub-devices and no clock.
        self.run_esphome("../foxess-gateway.yaml", "config")
        self.run_esphome("../foxess-gateway.yaml", "compile", "--only-generate")

    def test_relay_opt_in_and_pin_validation(self):
        path = self.root / "foxess-gateway.yaml"
        base = path.read_text()
        build = self.root / ".esphome/build/foxess-gateway"
        for settings in ([], ["enabled: false"], ["enabled: true"],
                         ["enabled: true", "certificate_sha256: " + "A" * 64,
                          "next_certificate_sha256: " + "B" * 64]):
            with self.subTest(settings=settings):
                block = "  cloud_relay:\n" + "".join(f"    {line}\n" for line in settings) if settings else ""
                path.write_text(base.replace("  telemetry_timeout:", block + "  telemetry_timeout:"))
                self.run_esphome("../foxess-gateway.yaml", "compile", "--only-generate")
                source = (build / "src/main.cpp").read_text()
                defines = (build / "src/esphome/core/defines.h").read_text()
                enabled = "enabled: true" in settings
                self.assertEqual("USE_FOXESS_CLOUD_RELAY" in defines, enabled)
                self.assertEqual("set_relay_switch(" in source, enabled)
                self.assertEqual("set_relay_status(" in source, enabled)
                self.assertEqual("SWITCH_ALWAYS_ON" in source, enabled)
                if enabled:
                    self.assertIn("CONFIG_LWIP_MAX_SOCKETS=16",
                                  (build / "sdkconfig.foxess-gateway").read_text())
                    if len(settings) == 1:
                        self.assertIn("0ff6d2d0b548f0a03dced31ce7621a8c9497bdc074d723bc152094e4d299c1b7", source)
                    else:
                        self.assertIn('configure_relay("' + 'a' * 64 + '", "' + 'b' * 64 + '")', source)
        for setting in ("certificate_sha256", "next_certificate_sha256"):
            block = f"  cloud_relay:\n    enabled: true\n    {setting}: '{'g' * 64}'\n"
            path.write_text(base.replace("  telemetry_timeout:", block + "  telemetry_timeout:"))
            result = self.run_esphome("../foxess-gateway.yaml", "config", success=False)
            self.assertIn("64-character hexadecimal SHA-256 certificate pin", result.stdout + result.stderr)

    def test_default_gateway_and_required_serial(self):
        text = (self.root / "examples/q1.yaml").read_text()
        path = self.root / "examples/default.yaml"
        path.write_text(text.replace("    gateway_id: foxess\n", ""))
        self.run_esphome(path.name, "compile", "--only-generate")
        path.write_text(text.replace('    serial: "Q1_SERIAL_NUMBER"\n', ""))
        result = self.run_esphome(path.name, "config", success=False)
        self.assertIn("serial is required", result.stdout + result.stderr)

    def test_sensor_metadata(self):
        # Inspect validated nested schemas, not just raw dictionary constants.
        from esphome import loader
        loader.install_meta_finder(ROOT / "components", ["foxess_gateway"])
        module = importlib.import_module("esphome.components.foxess_gateway.sensor")
        config = module.CONFIG_SCHEMA({
            "serial": "A", "ac_voltage": {"name": "V"}, "ac_current": {"name": "I"},
            "ac_frequency": {"name": "Hz"}, "generation": {"name": "Energy"},
            "free_heap": {"name": "Heap"}, "decoded_frames": {"name": "Frames"},
        })
        for key, unit in (("ac_voltage", "V"), ("ac_current", "A"), ("ac_frequency", "Hz"),
                          ("generation", "kWh"), ("free_heap", "B")):
            self.assertEqual(config[key]["unit_of_measurement"], unit)
        self.assertNotIn("unit_of_measurement", config["decoded_frames"])
        self.assertTrue(config["decoded_frames"]["disabled_by_default"])
        self.assertEqual(str(config["decoded_frames"]["state_class"]), "total_increasing")
        self.assertEqual(config["free_heap"]["entity_category"], "diagnostic")


if __name__ == "__main__":
    unittest.main()
