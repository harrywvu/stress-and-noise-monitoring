# IoT Noise Pollution Monitor

A full-stack IoT system that monitors environmental noise levels in real time using an ESP8266 microcontroller and a Flask web dashboard. Sensor data is collected every 5 seconds, stored in SQLite, and streamed live to a browser via Server-Sent Events (SSE).

---

## Features

- **Real-time noise monitoring** — KY-038 sound sensor sampled at 200 readings per cycle, mapped to approximate dB values
- **Environmental sensing** — DHT11 captures temperature and humidity alongside noise
- **Composite Stress Index** — weighted score (Noise 60% · Temperature 20% · Humidity 20%) classifies environment as `QUIET`, `MODERATE`, `NOISY`, or `DISTURBANCE`
- **Quiet-hours enforcement** — configurable time window flags noise alerts as violations
- **Live dashboard** — Chart.js charts, alert timeline, violation log, and daily summary stats; updates via SSE without polling
- **Dark / Light theme** — persisted via `localStorage`
- **LCD display** — 16×2 I2C display on the device shows live dB, stress category, quiet-hours status, and violation warnings

---

## Hardware

| Component | Role | Connection |
|---|---|---|
| ESP8266 NodeMCU v3 | Microcontroller + WiFi | — |
| KY-038 (analog out) | Sound level | `A0` |
| DHT11 | Temperature & Humidity | `D4` (GPIO2) |
| LCD 16×2 I2C | Local display | `D2` SDA / `D1` SCL |

### Wiring Summary

```
KY-038  AO  → A0       VCC → 3V3    GND → GND
DHT11   DATA → D4      VCC → 3V3    GND → GND
LCD     SDA  → D2      SCL → D1     VCC → VIN (5 V)  GND → GND
```

---

## Project Structure

```
├── SNP_alpha.ino      # Arduino firmware (ESP8266)
├── app.py             # Flask backend
└── templates/
    └── index.html     # Web dashboard (single-file, no build step)
```

> Flask expects `index.html` inside a `templates/` folder. Move it there before running.

---

## Quick Start

### 1 — Backend (Flask)

**Requirements:** Python 3.8+

```bash
pip install flask
python app.py
```

The server starts on `http://0.0.0.0:5000`. A `noise_monitor.db` SQLite database is created automatically on first run.

### 2 — Firmware (Arduino)

**Required libraries** (install via Arduino Library Manager):

- `DHT sensor library` — Adafruit
- `Adafruit Unified Sensor` — Adafruit
- `ArduinoJson` — Benoit Blanchon (v6.x)
- `LiquidCrystal I2C` — Frank de Brabander
- `NTPClient` — Fabrice Weinberg

Open `SNP_alpha.ino` and update the configuration block at the top:

```cpp
const char* WIFI_SSID  = "your-ssid";
const char* WIFI_PASS  = "your-password";
const char* SERVER_URL = "http://<server-ip>:5000/api/data";
const char* DEVICE_ID  = "noise-monitor-01";
```

Other tunable constants:

```cpp
const long  UTC_OFFSET  = 8 * 3600;  // Timezone offset in seconds (default UTC+8)
const int   QUIET_START = 23;         // Quiet hours start (24-hr)
const int   QUIET_END   = 7;          // Quiet hours end   (24-hr)
const float ALERT_DB    = 60.0;       // Alert threshold in dB
```

Flash to the ESP8266 via the Arduino IDE (board: **NodeMCU 1.0 (ESP-12E Module)**).

---

## API Reference

| Method | Endpoint | Description |
|---|---|---|
| `POST` | `/api/data` | Ingest a sensor reading (used by firmware) |
| `GET` | `/api/readings?limit=N` | Last N readings (max 500, default 60) |
| `GET` | `/api/summary` | Today's stats + hourly breakdown |
| `GET` | `/api/violations` | Last 50 quiet-hours violations |
| `GET` | `/api/stream` | SSE stream — pushes each new reading as JSON |

### POST `/api/data` — Payload

```json
{
  "device_id":    "noise-monitor-01",
  "noise_raw":    142,
  "noise_db":     47.3,
  "noise_alert":  false,
  "temperature":  28.5,
  "humidity":     72.0,
  "stress_index": 38.2,
  "violation":    false,
  "hour":         14
}
```

---

## Stress Index Formula

```
stress = (noise_norm × 0.6 + temp_norm × 0.2 + humidity_norm × 0.2) × 100

where:
  noise_norm    = clamp((noise_db  − 30) / 60, 0, 1)
  temp_norm     = clamp((temp      − 20) / 20, 0, 1)
  humidity_norm = clamp((humidity  − 30) / 60, 0, 1)
```

| Score | Label |
|---|---|
| 0 – 30 | QUIET |
| 31 – 60 | MODERATE |
| 61 – 80 | NOISY |
| 81 – 100 | DISTURBANCE |

---

## Dashboard

Open `http://<server-ip>:5000` in a browser once the Flask server is running.

- **Top cards** — live dB, Stress Index, temperature, humidity, alert state, violation count
- **Main chart** — rolling time-series of dB, Stress Index, temperature, and humidity
- **Alert timeline** — colour-coded bar for every reading (green / amber / red)
- **Stress trend chart** — Stress Index over time
- **Daily summary** — average/peak dB and Stress Index, alert and violation counts
- **Event distribution** — doughnut chart of normal vs. alert events
- **Violation log** — timestamped list of quiet-hours breaches
- **Event log** — scrollable feed of all incoming readings

---

## Notes

- The dB mapping is an approximation based on the KY-038's 10-bit ADC range (20–300 → 30–90 dB). It is not a calibrated acoustic measurement.
- The firmware applies a **peak-hold with exponential decay** (3 s hold, 0.7/0.3 blend) to smooth transient spikes before posting.
- SSE connections heartbeat every 25 seconds to stay alive through proxies and load balancers.
- The Flask dev server (`debug=True`) is fine for local/lab use. For a production deployment, use Gunicorn with an eventlet or gevent worker to support concurrent SSE clients.
