> [!IMPORTANT]
> **Development of FoxESS Gateway for ESPHome has been discontinued.**
> Use [FoxESS Local](https://github.com/040medien/foxess_local) for a much easier setup directly in Home Assistant.
> You can install it from the Home Assistant Marketplace by adding it as a custom integration repository.

# FoxESS Gateway for ESPHome

See your FoxESS inverter's solar production, energy totals and health in
Home Assistant with an ESP32-S3. The gateway works locally by default. Turn
on the optional FoxCloud relay if you also want to keep using the FoxCloud app.

## Will it work with my setup?

| Hardware | What we’ve verified |
| --- | --- |
| **ESP32-S3 DevKitC-1** | Recommended. Tested with two M1-800-E inverters reporting to Home Assistant and FoxCloud at the same time. |
| **ESP32-C3** | The firmware builds. Hardware testing is still pending. |
| **FoxESS Q1** | Example configurations are available. Testing with a physical Q1 is still pending. |

Home Assistant can show AC and PV power, per-input readings, lifetime energy,
temperature, operating state and M1 fault history. Live readings were checked
against the Python gateway. Manual tests also covered restart recovery,
extended operation and local-only network traffic.

If you need to pair inverters over Bluetooth without the FoxCloud app or set
M1 power limits directly from Home Assistant, use the
[Raspberry Pi gateway](https://github.com/040medien/foxess_local_gateway).

## Get started

You’ll need an ESP32-S3 board, **ESPHome 2026.11.0 or newer**, a 2.4 GHz home
Wi-Fi network, and a computer with Python and OpenSSL to build the firmware.

1. Clone this repository and keep the configuration alongside the
   `components` folder.

   ```sh
   git clone https://github.com/040medien/foxess-esphome.git
   cd foxess-esphome
   cp secrets.example.yaml secrets.yaml
   ```

2. Fill in [`secrets.yaml`](secrets.example.yaml) with your home Wi-Fi details,
   a password for the inverter Wi-Fi, an ESPHome API key and an OTA password.
   Use `openssl rand -base64 32` to generate the API key. Keep your secrets
   and generated certificate files private.
3. Choose how you want the inverter readings to appear in Home Assistant.

   - **MQTT discovery.** Use [`foxess-gateway.yaml`](foxess-gateway.yaml).
     Uncomment both the `mqtt:` and `mqtt_discovery:` blocks and add your
     broker credentials to `secrets.yaml`. Home Assistant should already
     be connected to the same MQTT broker. Inverters appear automatically
     once they connect and report.
   - **ESPHome integration.** Start from the [M1](examples/m1.yaml),
     [Q1](examples/q1.yaml) or [multiple inverter](examples/multiple_inverters.yaml)
     example and replace the placeholder serial numbers. Copy your secrets
     to `examples/secrets.yaml` and use the API encryption and OTA settings
     from [`foxess-gateway.yaml`](foxess-gateway.yaml). Flash the example
     you chose and add the board through Home Assistant’s ESPHome integration.

4. Generate the inverter-facing certificate once, flash the board, then use
   the FoxCloud app to move each inverter onto the **FoxESS-Local** Wi-Fi with
   the password you set. Keep the example’s inverter access point settings,
   including its static address, and leave `captive_portal:` disabled.

   ```sh
   ./tools/generate_cert.sh
   esphome run foxess-gateway.yaml
   ```

   If you chose a native ESPHome example, substitute its YAML path in the
   last command. Look for each inverter’s first readings in Home Assistant
   after it reconnects.

## Keep using FoxCloud

Add this under the existing `foxess_gateway:` section and flash the change.

```yaml
  cloud_relay:
    enabled: true
```

With the ESPHome integration connected, the **FoxESS Cloud Relay** switch starts
on at every boot. **FoxESS Cloud Relay Status** shows whether each inverter is
relaying or running locally. If the cloud connection fails, the gateway keeps
collecting local readings and retries automatically. Turning the switch off
reconnects active relay sessions in local mode and can interrupt a FoxCloud
firmware update.

Cloud Relay recognizes the alternate M1 startup message for Home Assistant
discovery. If telemetry arrives before the gateway identifies the inverter,
the ESPHome log reports `telemetry_missing_serial` once per connection with
the first frame's function, payload length and first four payload bytes.

## Moving from the Raspberry Pi gateway

Reuse the inverter Wi-Fi name and password so the inverters can reconnect
without being paired again. Shut down the Pi gateway before starting the ESP32.
Keep the same MQTT broker and topic prefix if you want to keep your existing
MQTT entities. Old Pi power-limit controls may still appear in Home Assistant
after the move. Direct local power-limit control is a Pi feature.

## Contributing

See [CONTRIBUTING.md](CONTRIBUTING.md) for tests, protocol details, networking
diagnostics and hardware validation.
