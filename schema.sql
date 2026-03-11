-- IoT Noise Pollution Monitor
-- Database Schema
-- Compatible with SQLite and MySQL/MariaDB

CREATE TABLE IF NOT EXISTS readings (
    id          INTEGER PRIMARY KEY AUTOINCREMENT,
    device_id   TEXT    NOT NULL,               -- e.g. "noise-monitor-01"
    noise_raw   INTEGER NOT NULL,               -- ADC value 0–1023
    noise_db    REAL    NOT NULL,               -- mapped dB value (~30–90)
    noise_alert INTEGER NOT NULL DEFAULT 0,     -- 1 if KY-038 DO triggered
    temperature REAL    NOT NULL,               -- DHT11 °C
    humidity    REAL    NOT NULL,               -- DHT11 % RH
    created_at  TEXT    NOT NULL                -- "YYYY-MM-DD HH:MM:SS"
);

-- Index for fast time-range queries on the dashboard
CREATE INDEX IF NOT EXISTS idx_readings_created
    ON readings (created_at DESC);