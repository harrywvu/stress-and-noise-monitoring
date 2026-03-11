"""
IoT Noise Pollution Monitor — Flask Backend
Run:  pip install flask
      python app.py
"""

import json
import queue
import sqlite3
import threading
from datetime import datetime, date
from flask import Flask, Response, g, jsonify, render_template, request

app = Flask(__name__)
DB_PATH = "noise_monitor.db"

# ── SSE broadcast ──────────────────────────────────────────
_clients: list[queue.Queue] = []
_clients_lock = threading.Lock()

def _broadcast(payload: dict):
    msg = json.dumps(payload)
    with _clients_lock:
        dead = []
        for q in _clients:
            try:
                q.put_nowait(msg)
            except queue.Full:
                dead.append(q)
        for q in dead:
            _clients.remove(q)

# ── Database ───────────────────────────────────────────────
def get_db():
    if "db" not in g:
        g.db = sqlite3.connect(DB_PATH)
        g.db.row_factory = sqlite3.Row
    return g.db

@app.teardown_appcontext
def close_db(e=None):
    db = g.pop("db", None)
    if db: db.close()

def init_db():
    with sqlite3.connect(DB_PATH) as db:
        db.execute("""
            CREATE TABLE IF NOT EXISTS readings (
                id           INTEGER PRIMARY KEY AUTOINCREMENT,
                device_id    TEXT    NOT NULL,
                noise_raw    INTEGER NOT NULL,
                noise_db     REAL    NOT NULL,
                noise_alert  INTEGER NOT NULL DEFAULT 0,
                temperature  REAL    NOT NULL,
                humidity     REAL    NOT NULL,
                stress_index REAL    NOT NULL DEFAULT 0,
                violation    INTEGER NOT NULL DEFAULT 0,
                hour         INTEGER NOT NULL DEFAULT 0,
                created_at   TEXT    NOT NULL
            )
        """)
        db.commit()
    print("[DB] Initialised → noise_monitor.db")

# ── Classify noise event ───────────────────────────────────
# We look at the last few readings to determine event type
_recent_alerts = []  # rolling window of recent alert timestamps

def classify_event(noise_db: float, alert: bool) -> str:
    now = datetime.now().timestamp()
    if alert:
        _recent_alerts.append(now)

    # Keep only last 60 seconds
    cutoff = now - 60
    recent = [t for t in _recent_alerts if t > cutoff]
    _recent_alerts[:] = recent

    if not alert:
        return "normal"
    if len(recent) >= 5:
        return "repeated_spike"
    # Check duration: if last alert was within 10s, it's a long spike
    if len(recent) >= 2 and (recent[-1] - recent[-2]) < 10:
        return "long_spike"
    return "short_spike"

# ── Routes ─────────────────────────────────────────────────

@app.route("/")
def index():
    return render_template("index.html")

@app.route("/api/data", methods=["POST"])
def receive_data():
    body = request.get_json(silent=True)
    if not body:
        return jsonify({"error": "Invalid JSON"}), 400

    required = ("device_id", "noise_raw", "noise_db", "temperature", "humidity")
    missing = [k for k in required if k not in body]
    if missing:
        return jsonify({"error": f"Missing fields: {missing}"}), 400

    now      = datetime.now().strftime("%Y-%m-%d %H:%M:%S")
    alert    = bool(body.get("noise_alert", False))
    event    = classify_event(float(body["noise_db"]), alert)

    row = {
        "device_id":    body["device_id"],
        "noise_raw":    int(body["noise_raw"]),
        "noise_db":     float(body["noise_db"]),
        "noise_alert":  int(alert),
        "temperature":  float(body["temperature"]),
        "humidity":     float(body["humidity"]),
        "stress_index": float(body.get("stress_index", 0)),
        "violation":    int(bool(body.get("violation", False))),
        "hour":         int(body.get("hour", datetime.now().hour)),
        "created_at":   now,
    }

    db = get_db()
    cur = db.execute("""
        INSERT INTO readings
            (device_id, noise_raw, noise_db, noise_alert,
             temperature, humidity, stress_index, violation, hour, created_at)
        VALUES
            (:device_id, :noise_raw, :noise_db, :noise_alert,
             :temperature, :humidity, :stress_index, :violation, :hour, :created_at)
    """, row)
    db.commit()
    row["id"]    = cur.lastrowid
    row["event"] = event

    _broadcast(row)

    print(f"[POST] {now} | {row['noise_db']} dB | stress {row['stress_index']} | {'VIOLATION' if row['violation'] else 'ok'}")
    return jsonify({"status": "ok", "id": row["id"]}), 201


@app.route("/api/readings")
def get_readings():
    limit = min(int(request.args.get("limit", 60)), 500)
    db = get_db()
    rows = db.execute(
        "SELECT * FROM readings ORDER BY id DESC LIMIT ?", (limit,)
    ).fetchall()
    return jsonify([dict(r) for r in reversed(rows)])


@app.route("/api/summary")
def get_summary():
    """Daily summary stats."""
    db  = get_db()
    today = date.today().strftime("%Y-%m-%d")

    stats = db.execute("""
        SELECT
            COUNT(*)                          AS total,
            ROUND(AVG(noise_db), 1)           AS avg_db,
            ROUND(MAX(noise_db), 1)           AS peak_db,
            ROUND(AVG(stress_index), 1)       AS avg_stress,
            ROUND(MAX(stress_index), 1)       AS peak_stress,
            SUM(noise_alert)                  AS alert_count,
            SUM(violation)                    AS violation_count
        FROM readings
        WHERE created_at LIKE ?
    """, (f"{today}%",)).fetchone()

    # Event type breakdown (all time, last 200)
    events = db.execute("""
        SELECT
            SUM(CASE WHEN noise_alert=0 THEN 1 ELSE 0 END)  AS normal,
            SUM(CASE WHEN noise_alert=1 THEN 1 ELSE 0 END)  AS alerts
        FROM (SELECT * FROM readings ORDER BY id DESC LIMIT 200)
    """).fetchone()

    # Hourly average noise for today
    hourly = db.execute("""
        SELECT hour, ROUND(AVG(noise_db),1) as avg_db, COUNT(*) as cnt
        FROM readings
        WHERE created_at LIKE ?
        GROUP BY hour
        ORDER BY hour
    """, (f"{today}%",)).fetchall()

    return jsonify({
        "today":   dict(stats),
        "events":  dict(events),
        "hourly":  [dict(r) for r in hourly],
    })


@app.route("/api/violations")
def get_violations():
    """Recent quiet-hours violations."""
    db   = get_db()
    rows = db.execute("""
        SELECT id, noise_db, stress_index, created_at
        FROM readings
        WHERE violation = 1
        ORDER BY id DESC
        LIMIT 50
    """).fetchall()
    return jsonify([dict(r) for r in rows])


@app.route("/api/stream")
def stream():
    def generate():
        q: queue.Queue = queue.Queue(maxsize=30)
        with _clients_lock:
            _clients.append(q)
        try:
            while True:
                try:
                    msg = q.get(timeout=25)
                    yield f"data: {msg}\n\n"
                except queue.Empty:
                    yield ": heartbeat\n\n"
        except GeneratorExit:
            pass
        finally:
            with _clients_lock:
                if q in _clients:
                    _clients.remove(q)

    return Response(generate(), mimetype="text/event-stream",
                    headers={"Cache-Control": "no-cache", "X-Accel-Buffering": "no"})


if __name__ == "__main__":
    init_db()
    print("[SERVER] Running on http://0.0.0.0:5000")
    app.run(host="0.0.0.0", port=5000, debug=True, threaded=True)