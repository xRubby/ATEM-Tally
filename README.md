# ATEM Tally

A simple tally system for **Blackmagic ATEM switchers**, based on an **ESP32-S3 Matrix**.

The system displays camera tally status using an 8×8 LED matrix, indicating whether a camera is currently in **Program** or **Preview**.

## Hardware

- [Waveshare ESP32-S3-Matrix](https://link.amazon/B0h92eHOv) – Main hardware device, featuring an 8×8 LED matrix.

## Features

- Integration with Blackmagic ATEM switchers.
- Camera number displayed on the LED matrix.
- **Red** – Program
- **Green** – Preview
- **Off** – Camera not selected.
- Built-in web interface for device configuration.
- Wi-Fi connectivity with DHCP or static IP configuration.
- Tally status forwarding between devices.

## Tally Forwarding

Blackmagic ATEM switchers support a limited number of simultaneous network connections (approximately 8, depending on the model and configuration).

To avoid using up all available connections, this project supports **Tally Forwarding**.

Instead of connecting every tally device directly to the ATEM, you can connect one tally to the ATEM and configure the other tally devices to use the IP address of that first tally as their ATEM IP.

The first tally receives the tally information from the ATEM and forwards it to the other devices.

This allows you to:
- Reduce the number of direct connections to the ATEM.
- Connect multiple tally devices through a single upstream tally.
- Build a simple network of interconnected tally devices.

**Example:**

```text
          Blackmagic ATEM
                 |
                 |
             Tally 1
                 |
          +------+------+
          |             |
       Tally 2        Tally 3
          |             |
       Tally 4        Tally 5
```

For Tally 2, Tally 3 and the other downstream devices, simply enter the IP address of Tally 1 in the ATEM IP configuration field.

## Initial Setup

On the first startup, the ESP32 automatically creates its own Wi-Fi access point:

- **Wi-Fi Network:** `Tally-Setup`
- **Password:** None (open network)
- **Configuration Page:** [http://192.168.4.1](http://192.168.4.1)

To configure your tally device:

1. Power on the ESP32.
2. Connect your computer or smartphone to the `Tally-Setup` Wi-Fi network.
3. Open [http://192.168.4.1](http://192.168.4.1) in your browser.
4. Enter your Wi-Fi credentials and configure the device settings.
5. Save the configuration. The ESP32 will restart and connect to your Wi-Fi network.

If the device cannot connect to the configured Wi-Fi network, it automatically enables the `Tally-Setup` access point again, allowing you to access the configuration page.

**Note:** You can also reset the saved configuration by holding the ESP32 **BOOT** button for 5 seconds. The device will restart and enter setup mode.

## Project Structure

- `Arduino/` – Firmware for the ESP32-S3 Matrix.
- `Tally Dashboard/` – Optional dashboard to automatically discover, group and access all tally devices from a single interface.

The dashboard is completely optional and is not required for the tally system to work.

## Dashboard

The optional dashboard:
- Automatically discovers tally devices on the local network.
- Displays their status (online/offline, Program/Preview).
- Provides quick access to each device's configuration page.
- Allows manual device addition via IP address.

The dashboard can be run directly with **Python 3** (no additional libraries required) or using **Docker Compose**.

### Run with Python

Make sure Python 3 is installed.

```bash
python3 tally_dashboard.py
```

Then open [http://localhost:8080](http://localhost:8080).

#### Command-line Options

The dashboard supports the following optional parameters:

| Parameter | Default | Description |
|---|---|---|
| `--port` | `8080` | Web interface port. |
| `--host` | `127.0.0.1` | Address on which the web server listens. Use `0.0.0.0` to allow access from other devices on the network, such as a smartphone. |
| `--broadcast` | Automatic | Specify a network broadcast address for device discovery. Can be used multiple times. |
| `--no-browser` | Disabled | Prevents the dashboard from automatically opening a browser at startup. |

#### Examples

**Allow access from other devices on the network:**

```bash
python3 tally_dashboard.py --host 0.0.0.0
```

**Use a custom web port:**

```bash
python3 tally_dashboard.py --port 9000
```

**Specify a broadcast address manually:**

```bash
python3 tally_dashboard.py --broadcast 192.168.1.255
```

You can specify multiple broadcast addresses:

```bash
python3 tally_dashboard.py --broadcast 192.168.1.255 --broadcast 10.0.0.255
```

**Start without automatically opening the browser:**

```bash
python3 tally_dashboard.py --no-browser
```

**Combine multiple options:**

```bash
python3 tally_dashboard.py --host 0.0.0.0 --port 8080 --no-browser
```

### Run with Docker Compose

Make sure Docker and Docker Compose are installed.

From the directory containing the `docker-compose.yml`, `Dockerfile` and `main.py` files, run:

```bash
docker compose up -d --build
```

The dashboard will be available at:

`http://<your-machine-ip>:8080`

To view the logs:

```bash
docker compose logs -f
```

To stop the dashboard:

```bash
docker compose down
```

**Docker Compose configuration (`docker-compose.yml`):**

```yaml
services:
  tally-dashboard:
    build: .
    container_name: tally-dashboard
    restart: unless-stopped
    network_mode: host
    volumes:
      - tally-data:/data

volumes:
  tally-data:
```

**Note:** `network_mode: host` is used to allow UDP broadcast discovery of tally devices on the local network. This configuration is intended for Linux. With host networking, port 8080 is directly exposed on the host, so a `ports` section is not required. The Docker volume preserves the dashboard's device list across container restarts.

## Future Development

- **OTA (Over-The-Air) Updates** – Add the ability to update the ESP32 firmware over Wi-Fi, without requiring a USB connection.

## Credits

Inspired by:

- [ATEM Tally Light with ESP8266](https://github.com/AronHetLam/ATEM_tally_light_with_ESP8266) by [AronHetLam](https://github.com/AronHetLam).

Developed with the assistance of **[Claude Code](https://claude.com/product/claude-code)**.
