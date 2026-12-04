# -*- coding: utf-8 -*-
"""
mqtt_to_db.py -- MQTT light data -> SQLite / MySQL logger.

Subscribes to ao/+/light (QoS 1), parses the JSON payload emitted by
AOSimulator's DeviceFarm, and batches INSERTs into a `light_log` table.

Two backends, selected by --backend:
  * sqlite (default): zero-deployment single file next to this script
  * mysql            : connect to any MySQL/MariaDB over TCP (e.g. the VM)

Examples
--------
SQLite (default):
  python mqtt_to_db.py --broker 192.168.5.50:1883
MySQL (Ubuntu VM):
  python mqtt_to_db.py --broker 192.168.5.50:1883 --backend mysql \
      --mysql-host 192.168.5.50 --mysql-user chat --mysql-password chat123456 \
      --mysql-db tcp_chat

Ctrl+C flushes the pending batch before exiting.
"""
import argparse
import json
import os
import signal
import sys
import time
from datetime import datetime
from collections import Counter

import paho.mqtt.client as mqtt


# ---------------------------------------------------------------------------
# Database sink: hides the small SQL dialect differences between the backends
# ---------------------------------------------------------------------------
class DbSink:
    def __init__(self, backend, batch, flush_ms, **kw):
        self.backend = backend
        self.batch_limit = batch
        self.flush_interval = flush_ms / 1000.0
        self.rows = []
        self.inserted = 0
        self.by_device = Counter()
        self.last_flush = time.monotonic()

        if backend == "sqlite":
            import sqlite3
            path = kw.get("sqlite_path") or os.path.join(
                os.path.dirname(os.path.abspath(__file__)), "mqtt_light.db")
            self.conn = sqlite3.connect(path)
            self.ph = "?"
            self.ddl = (
                "CREATE TABLE IF NOT EXISTS light_log ("
                "id INTEGER PRIMARY KEY AUTOINCREMENT,"
                "ts TEXT NOT NULL,"
                "recv_ts TEXT NOT NULL,"
                "device TEXT NOT NULL,"
                "value INTEGER NOT NULL)"
            )
            self.idx = "CREATE INDEX IF NOT EXISTS idx_light_device ON light_log(device)"
            self.insert_sql = (
                "INSERT INTO light_log (ts, recv_ts, device, value) "
                "VALUES (?, ?, ?, ?)")
            print("[db] sqlite -> %s" % path)
        else:
            import pymysql
            self.conn = pymysql.connect(
                host=kw["mysql_host"], port=kw["mysql_port"],
                user=kw["mysql_user"], password=kw["mysql_password"],
                database=kw["mysql_db"], charset="utf8mb4",
                autocommit=False, connect_timeout=5)
            self.ph = "%s"
            self.ddl = (
                "CREATE TABLE IF NOT EXISTS light_log ("
                "id BIGINT AUTO_INCREMENT PRIMARY KEY,"
                "ts VARCHAR(32) NOT NULL,"
                "recv_ts VARCHAR(32) NOT NULL,"
                "device VARCHAR(64) NOT NULL,"
                "value INT NOT NULL,"
                "KEY idx_light_device (device),"
                "KEY idx_light_ts (ts)) DEFAULT CHARSET=utf8mb4"
            )
            self.idx = None  # covered by KEY in CREATE TABLE
            self.insert_sql = (
                "INSERT INTO light_log (ts, recv_ts, device, value) "
                "VALUES (%s, %s, %s, %s)")
            print("[db] mysql -> %s:%d/%s" % (
                kw["mysql_host"], kw["mysql_port"], kw["mysql_db"]))

        cur = self.conn.cursor()
        cur.execute(self.ddl)
        if self.idx:
            cur.execute(self.idx)
        self.conn.commit()
        cur.close()

    def add(self, ts, device, value):
        recv_ts = datetime.now().isoformat(timespec="milliseconds")
        self.rows.append((ts, recv_ts, device, value))
        self.by_device[device] += 1
        if len(self.rows) >= self.batch_limit:
            self.flush()

    def flush(self, force=False):
        if not self.rows:
            return
        now = time.monotonic()
        if not force and (now - self.last_flush) < self.flush_interval:
            return
        cur = self.conn.cursor()
        cur.executemany(self.insert_sql, self.rows)
        self.conn.commit()
        cur.close()
        self.inserted += len(self.rows)
        print("[db] commit %d rows (total=%d, by_device=%s)" % (
            len(self.rows), self.inserted, dict(self.by_device)), flush=True)
        self.rows.clear()
        self.last_flush = now

    def close(self):
        self.flush(force=True)
        self.conn.close()
        print("[db] closed. grand total=%d" % self.inserted, flush=True)


# ---------------------------------------------------------------------------
# MQTT callbacks
# ---------------------------------------------------------------------------
def on_connect(client, userdata, flags, reason_code, properties):
    if reason_code == 0:
        print("[mqtt] connected, subscribing...", flush=True)
        client.subscribe(userdata["topic"], qos=1)
    else:
        print("[mqtt] connect failed: %s" % reason_code, flush=True)


def on_disconnect(client, userdata, disconnect_flags, reason_code, properties):
    print("[mqtt] disconnected (rc=%s), will auto-reconnect" % reason_code,
          flush=True)


def on_subscribe(client, userdata, mid, granted_qos, properties):
    granted = [getattr(g, "value", g) for g in granted_qos]
    print("[mqtt] subscribed: %s (granted QoS=%s)" % (
        userdata["topic"], granted), flush=True)


def on_message(client, userdata, msg):
    sink = userdata["sink"]
    try:
        obj = json.loads(msg.payload.decode("utf-8"))
        ts = obj.get("ts", "")
        # payload 缺 device 字段时（如 AoMonitor 网关 ao/gateway/light）从 topic 取
        device = obj.get("device") or msg.topic.split("/")[1]
        value = int(obj.get("ao", 0))
        sink.add(ts, device, value)
    except Exception as exc:  # keep the loop alive on a single bad frame
        print("[mqtt] bad payload on %s: %s" % (msg.topic, exc), flush=True)


# ---------------------------------------------------------------------------
def parse_args():
    p = argparse.ArgumentParser(description="MQTT light -> SQLite/MySQL logger")
    p.add_argument("--broker", default="192.168.5.50:1883",
                   help="MQTT host:port (default: 192.168.5.50:1883)")
    p.add_argument("--topic", default="ao/+/light",
                   help="subscription topic filter (default: ao/+/light)")
    p.add_argument("--backend", choices=("sqlite", "mysql"), default="sqlite")
    p.add_argument("--sqlite", dest="sqlite_path", default=None,
                   help="SQLite file path (default: ./mqtt_light.db)")
    p.add_argument("--mysql-host", default="192.168.5.50")
    p.add_argument("--mysql-port", type=int, default=3306)
    p.add_argument("--mysql-user", default="chat")
    p.add_argument("--mysql-password", default="chat123456")
    p.add_argument("--mysql-db", default="tcp_chat")
    p.add_argument("--batch", type=int, default=100,
                   help="commit after N rows (default: 100)")
    p.add_argument("--flush-ms", type=int, default=2000,
                   help="also commit every N ms (default: 2000)")
    return p.parse_args()


def main():
    args = parse_args()
    host, _, port = args.broker.partition(":")
    port = int(port or 1883)

    sink_kw = dict(sqlite_path=args.sqlite_path,
                   mysql_host=args.mysql_host, mysql_port=args.mysql_port,
                   mysql_user=args.mysql_user, mysql_password=args.mysql_password,
                   mysql_db=args.mysql_db)
    sink = DbSink(args.backend, args.batch, args.flush_ms, **sink_kw)

    client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2,
                         client_id="ao-logger-%d" % os.getpid(),
                         clean_session=True)
    client.on_connect = on_connect
    client.on_disconnect = on_disconnect
    client.on_subscribe = on_subscribe
    client.on_message = on_message
    client.user_data_set({"topic": args.topic, "sink": sink})
    client.reconnect_delay_set(min_delay=1, max_delay=10)

    stop = {"flag": False}

    def handle_sigint(signum, frame):
        stop["flag"] = True

    signal.signal(signal.SIGINT, handle_sigint)
    signal.signal(signal.SIGTERM, handle_sigint)   # kill <pid> also flushes

    client.connect_async(host, port, keepalive=30)
    client.loop_start()
    print("[mqtt] connecting to %s:%d, topic=%s" % (host, port, args.topic),
          flush=True)
    try:
        while not stop["flag"]:
            sink.flush()
            time.sleep(0.25)
    finally:
        client.loop_stop()
        client.disconnect()
        sink.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
