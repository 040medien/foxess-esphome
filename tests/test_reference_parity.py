"""Check committed vectors against a supplied working Python checkout.

Usage: python3 tests/test_reference_parity.py /path/to/inverter
The same committed vectors are exercised by production C++ decoder/session/
entity-manager tests. This script reads the reference but never modifies it.
"""
import importlib.util
import json
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]


def load(root, name):
    spec = importlib.util.spec_from_file_location(
        f"reference_{name}", root / "foxess_local_cloud" / f"{name}.py")
    module = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = module
    spec.loader.exec_module(module)
    return module


def main():
    reference = Path(sys.argv[1]).resolve()
    telemetry = load(reference, "telemetry")
    protocol = load(reference, "protocol")
    vectors = json.loads((ROOT / "tests/fixtures/telemetry.json").read_text())
    for case in vectors["cases"]:
        payload = bytes.fromhex(case["payload"])
        actual = telemetry.decode_telemetry(payload, model=case["model"]).as_dict()
        assert actual == case["expected"], f"Telemetry drift for {case['model']}"
        code = telemetry.fault_code_for(tuple(telemetry.u16(payload, off) for off in (100, 102, 104, 106)), telemetry.u16(payload, 98))
        assert code == case["raw_fault_code"]
        assert telemetry.fault_code_message_for(code) == case["raw_fault_message"]
    # These are the registration variants encoded in golden.h. Check their ACKs
    # against the committed bytes rather than regenerating fixtures in place.
    import re
    header = (ROOT / "tests/fixtures/golden.h").read_text()
    arrays = {name: bytes(map(int, values.split(','))) for name, values in re.findall(
        r'inline const uint8_t (\w+)\[\] = \{([\d,]+)\};', header)}
    for variant in (48, 49):
        responder = protocol.BootstrapResponder()
        for step in range(3):
            frame = protocol.parse_frame(arrays[f"reg_{variant}_{step}"])
            assert responder.response_for(frame) == arrays[f"ack_{variant}_{step}"]
    print(f"PASS: working Python reference agrees with {len(vectors['cases'])} telemetry vectors and both bootstrap variants")


if __name__ == "__main__":
    main()
