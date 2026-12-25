"""Exercise 0.1.18 database migration with synthetic profiles on an isolated Windows runner."""
import base64
import json
import os
import pathlib
import sqlite3
import subprocess
import sys

if os.environ.get("RUNNER_ENVIRONMENT") != "github-hosted":
    raise RuntimeError("Use an isolated hosted Windows runner")
app = pathlib.Path(sys.argv[1]).resolve()
data = pathlib.Path(sys.argv[2]).resolve()
db = data / "config/throne.db"
db.parent.mkdir(exist_ok=True, parents=True)
if db.exists():
    raise FileExistsError(db)
profile = {
    "type": "wireguard", "tag": "test", "address": ["10.0.0.2/32"],
    "private_key": base64.b64encode(os.urandom(32)).decode(),
    "peers": [{"address": "192.0.2.1", "port": 51820, "public_key": base64.b64encode(os.urandom(32)).decode(),
               "allowed_ips": ["10.20.0.0/16"]}],
}
# Frozen 0.1.18 schema. Do not replace it with the schema under test.
connection = sqlite3.connect(db)
with connection:
    connection.executescript("""
CREATE TABLE IF NOT EXISTS groups (
    id INTEGER PRIMARY KEY,
    archive INTEGER NOT NULL DEFAULT 0,
    skip_auto_update INTEGER NOT NULL DEFAULT 0,
    name TEXT NOT NULL DEFAULT '',
    url TEXT,
    info TEXT,
    sub_last_update INTEGER NOT NULL DEFAULT 0,
    front_proxy_id INTEGER NOT NULL DEFAULT -1,
    landing_proxy_id INTEGER NOT NULL DEFAULT -1,
    column_width_json TEXT,
    profiles_json TEXT NOT NULL DEFAULT '[]',
    scroll_last_profile INTEGER NOT NULL DEFAULT -1,
    auto_clear_unavailable INTEGER NOT NULL DEFAULT 0,
    test_sort_by INTEGER NOT NULL DEFAULT 0,
    traffic_sort_by INTEGER NOT NULL DEFAULT 0,
    test_items_to_show INTEGER NOT NULL DEFAULT 0,
    sort_method INTEGER NOT NULL DEFAULT 0,
    sort_descending INTEGER NOT NULL DEFAULT 0,
    auto_switch_profiles_json TEXT NOT NULL DEFAULT '[]',
    created_at INTEGER NOT NULL DEFAULT (strftime('%s', 'now')),
    updated_at INTEGER NOT NULL DEFAULT (strftime('%s', 'now'))
);
CREATE TABLE IF NOT EXISTS groups_order (
    group_id INTEGER NOT NULL PRIMARY KEY,
    display_order INTEGER NOT NULL
);
CREATE TABLE IF NOT EXISTS profiles (
    id INTEGER PRIMARY KEY,
    type TEXT NOT NULL,
    name TEXT,
    gid INTEGER NOT NULL DEFAULT 0,
    latency INTEGER NOT NULL DEFAULT 0,
    is_broken INTEGER NOT NULL DEFAULT 0,
    dl_speed TEXT,
    ul_speed TEXT,
    test_country TEXT,
    ip_out TEXT,
    outbound_json TEXT NOT NULL,
    traffic_dl INTEGER NOT NULL DEFAULT 0,
    traffic_up INTEGER NOT NULL DEFAULT 0,
    created_at INTEGER NOT NULL DEFAULT (strftime('%s', 'now')),
    updated_at INTEGER NOT NULL DEFAULT (strftime('%s', 'now')),
    FOREIGN KEY(gid) REFERENCES groups(id) ON DELETE CASCADE
);
    INSERT INTO groups (id, name, url, profiles_json, auto_switch_profiles_json)
        VALUES (1, 'Test', '', '[1,2]', '[1]');
    INSERT INTO groups_order VALUES (1, 0);
    """)
    connection.executemany("INSERT INTO profiles(id,type,name,gid,is_broken,outbound_json) VALUES (?, 'wireguard', ?, 1, ?, ?)",
                           [(i, f"test-{i}", i-1, json.dumps(profile)) for i in (1, 2)])
connection.close()
for run in (1, 2):
    out = data / f"dump-{run}"
    subprocess.run([app, "-dump-configs", out, "-appdata", data], cwd=app.parent, check=True, timeout=60)
    if not (out / "profile-1.json").exists():
        print((out / "manifest.json").read_text(encoding="utf-8")[:1200])
        raise RuntimeError("Missing offline configuration")
    config = (out / "profile-1.json").read_text(encoding="utf-8")
    assert "10.20.0.0/16" in config and "allowed_ips" in config
    assert profile["private_key"] in config
    connection = sqlite3.connect(db)
    with connection:
        rows = connection.execute("SELECT id,is_broken,outbound_json FROM profiles ORDER BY id").fetchall()
        assert [(i, b) for i, b, _ in rows] == [(1, 0), (2, 1)]
        assert all(row[2].startswith("enc:v1:dpapi:") for row in rows)
        assert json.loads(connection.execute("SELECT auto_switch_profiles_json FROM groups WHERE id=1").fetchone()[0]) == [1]
    connection.close()
print("0.1.18 migration, DPAPI reopen, auto-switch selection and WireGuard AllowedIPs OK")
