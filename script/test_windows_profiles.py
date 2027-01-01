"""Exercise 0.1.18 database migration with synthetic profiles on an isolated Windows runner."""
import argparse
import base64
import contextlib
import json
import os
import pathlib
import secrets
import sqlite3
import subprocess
import tempfile
import time
import zlib

if os.name != "nt" or os.environ.get("RUNNER_ENVIRONMENT") != "github-hosted" or not __debug__:
    raise RuntimeError("Use an isolated hosted Windows runner")
parser = argparse.ArgumentParser()
parser.add_argument("app", type=pathlib.Path)
parser.add_argument("data", type=pathlib.Path)
parser.add_argument("--mode", choices=["stage", "seed", "legacy", "verify", "import", "reopen"], default="stage")
args = parser.parse_args()
app = args.app.resolve(strict=True)
data = args.data.resolve()
db = data / "config/throne.db"


# Fixed, synthetic test data, never used to make a connection.
def synthetic_key(offset):
    return base64.b64encode(bytes(range(offset, offset + 32))).decode()


profile = {
    "type": "wireguard", "tag": "test", "address": ["10.0.0.2/32"],
    "private_key": synthetic_key(1),
    "peers": [{"address": "192.0.2.1", "port": 51820, "public_key": synthetic_key(40),
               "allowed_ips": ["10.20.0.0/16", "::/0"]}],
}
awg = {
    "jc": 3, "jmin": 8, "jmax": 36, "s1": 18, "s2": 29, "s3": 16, "s4": 20,
    "header_protection_key": synthetic_key(80), "content_padding_addition": 24,
    "rekey_after_time": 90, "random_trailers": True,
}
settings = {
    "autorun_initialized": "true", "disable_tray": "true", "remember_enable": "false",
    "auto_switch_enabled": "true", "auto_speedtest_update": "75", "auto_switch_speed_threshold": "37",
    "current_group": "1", "language": "4", "direct_dns": "9.9.9.9",
    "tun_mode_enabled": "false", "system_proxy_enabled": "false", "system_dns_set": "false",
    "enable_tun_routing": "false", "disable_win_admin": "true",
}


# Frozen 0.1.18 schema. Do not replace it with the schema under test.
def seed(connection):
    connection.executescript("""
CREATE TABLE settings (key TEXT PRIMARY KEY, value TEXT NOT NULL);
CREATE TABLE entity_ids (profile_last_id INTEGER NOT NULL DEFAULT 0,
    group_last_id INTEGER NOT NULL DEFAULT 0, route_profile_last_id INTEGER NOT NULL DEFAULT 0);
INSERT INTO entity_ids VALUES (2,1,0);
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
    INSERT INTO groups (id, name, url, profiles_json, auto_switch_profiles_json, sort_method, sort_descending)
        VALUES (1, 'Test', '', '[1,2]', '[1]', 4, 1);
    INSERT INTO groups_order VALUES (1, 0);
    """)
    connection.executemany("INSERT INTO settings VALUES (?, ?)", {
        **settings, "direct_dns_strategy": "ipv4_only", "remote_dns_strategy": "prefer_ipv4",
    }.items())
    if args.mode == "stage":
        connection.executemany("INSERT INTO settings VALUES (?, ?)", {
            "remote_api_enable": "true", "remote_api_lan": "false", "remote_api_port": "19095",
            "remote_api_key": secrets.token_urlsafe(32),
        }.items())
    connection.executemany("INSERT INTO profiles(id,type,name,gid,is_broken,outbound_json) VALUES (?, 'wireguard', ?, 1, ?, ?)",
                           [(1, "test", 0, json.dumps(profile)),
                            (2, "awg", 1, json.dumps(dict(profile, tag="awg", amnezia_wg=awg)))])
    connection.commit()


def check_database(legacy=False):
    with contextlib.closing(sqlite3.connect(db.as_uri() + "?mode=ro", uri=True)) as connection:
        assert connection.execute("PRAGMA integrity_check").fetchone() == ("ok",)
        rows = connection.execute("SELECT id,is_broken,outbound_json FROM profiles ORDER BY id").fetchall()
        flags = [(i, b) for i, b, _ in rows]
        assert flags == [(1, 0), (2, 1)], flags
        assert all(row[2].startswith("enc:v1:dpapi:") for row in rows)
        selected, sort = connection.execute("SELECT auto_switch_profiles_json,test_sort_by FROM groups WHERE id=1").fetchone()
        assert json.loads(selected) == [1] and sort == (0 if legacy else 4), (selected, sort)
        saved = dict(connection.execute("SELECT key,value FROM settings"))
        for key, value in settings.items():
            assert saved.get(key) == value, (key, saved.get(key))
        if not legacy:
            assert saved["direct_dns_disable_ipv6"] == "true" and saved["remote_dns_disable_ipv6"] == "false"
            assert "direct_dns_strategy" not in saved and "remote_dns_strategy" not in saved


def dump_configs(directory, out):
    subprocess.run([app, "-dump-configs", out, "-appdata", directory], cwd=app.parent,
                   check=True, timeout=60, creationflags=subprocess.CREATE_NO_WINDOW)


def check_first_run():
    # -dump-configs opens the real database offline and requires the file to exist.
    with tempfile.TemporaryDirectory() as tmp:
        directory = pathlib.Path(tmp)
        path = directory / "config/throne.db"
        path.parent.mkdir()
        path.touch()
        dump_configs(directory, directory / "dump")
        with contextlib.closing(sqlite3.connect(path)) as connection:
            saved = dict(connection.execute("SELECT key,value FROM settings"))
            assert connection.execute("SELECT COUNT(*) FROM profiles").fetchone() == (0,)
            assert connection.execute("SELECT COUNT(*) FROM groups WHERE COALESCE(url,'') <> ''").fetchone() == (0,)
            assert not any(saved.get(key) for key in ("inbound_pass", "remote_api_key", "webdav_pass", "warp_private_key"))
            active = int(saved["current_route_id"])
            routes = dict(connection.execute("SELECT id,name FROM route_profiles"))
            assert routes[active] == saved["active_routing"]
            edits = {"auto_speedtest_update": "-75", "sub_auto_update": "-90", "direct_dns": "192.0.2.53"}
            connection.executemany("UPDATE settings SET value=? WHERE key=?", [(v, k) for k, v in edits.items()])
            connection.execute("UPDATE route_rules SET disabled=1 WHERE route_profile_id=?", (active,))
            rules_query = "SELECT * FROM route_rules ORDER BY route_profile_id,rule_order"
            rules = connection.execute(rules_query).fetchall()
            assert rules
            connection.commit()
        dump_configs(directory, directory / "dump")
        with contextlib.closing(sqlite3.connect(path.as_uri() + "?mode=ro", uri=True)) as connection:
            saved = dict(connection.execute("SELECT key,value FROM settings"))
            assert all(saved.get(k) == v for k, v in edits.items())
            assert int(saved["current_route_id"]) == active
            assert dict(connection.execute("SELECT id,name FROM route_profiles")) == routes
            assert connection.execute(rules_query).fetchall() == rules


def check_dump(out):
    dump_configs(data, out)
    for i in (1, 2):
        document = json.loads((out / f"profile-{i}.json").read_text(encoding="utf-8"))
        assert "error" not in document, document.get("error")
        config = document["singbox"]
        endpoint = next(e for e in config["endpoints"] if e["type"] == "wireguard")
        allowed = endpoint["peers"][0]["allowed_ips"]
        assert allowed == ["10.20.0.0/16"], allowed
        assert endpoint["private_key"] == profile["private_key"]
        if i == 2:
            for key, value in awg.items():
                assert str(endpoint["amnezia_wg"][key]) == str(value), key
    if args.mode == "stage":
        assert "geoip-ru" in json.dumps(config["route"])
    if args.mode == "reopen":
        with contextlib.closing(sqlite3.connect(db.as_uri() + "?mode=ro", uri=True)) as connection:
            profile_id, stored = connection.execute("SELECT id,outbound_json FROM profiles WHERE id > 2").fetchone()
            assert stored.startswith("enc:v1:dpapi:")
            selected = connection.execute("SELECT auto_switch_profiles_json FROM groups WHERE id=1").fetchone()[0]
            assert set(json.loads(selected)) == {1, profile_id}, selected
        doc = json.loads((out / f"profile-{profile_id}.json").read_text(encoding="utf-8"))
        endpoint = next(e for e in doc["singbox"]["endpoints"] if e["type"] == "wireguard")
        assert endpoint["mtu"] == 1336 and endpoint["peers"][0]["allowed_ips"] == ["10.33.0.0/16"]
        assert endpoint["amnezia_wg"]["header_protection_key"] == awg["header_protection_key"]
        assert str(endpoint["amnezia_wg"]["content_padding_addition"]) == "24"
        print("Reopened vpn:// import with MTU, AllowedIPs, HPK, CPA and correct group selection")


def import_link():
    # Talk to the running GUI through its own client. No tunnel, no external listener.
    with contextlib.closing(sqlite3.connect(db.as_uri() + "?mode=ro", uri=True)) as connection:
        local = dict(connection.execute("SELECT key,value FROM settings WHERE key LIKE 'remote_api_%'"))
    assert local["remote_api_lan"] == "false"
    env = dict(os.environ, THRONE_KEY=local["remote_api_key"], THRONE_ADDR="127.0.0.1:19095")

    def client(*argv, payload=None):
        return subprocess.run([os.environ["THRONECTL"], *argv], env=env, text=True, encoding="utf-8",
                              input=payload, capture_output=True, timeout=30, creationflags=subprocess.CREATE_NO_WINDOW)

    for attempt in range(30):
        reply = client("call", "GET", "/v1/status")
        if reply.returncode == 0:
            status = json.loads(reply.stdout)
            assert not status["tun"] and not status["system_proxy"] and not status["capabilities"]["headless"], status
            if status["core"] and status["state"] == "idle":
                break
        time.sleep(1)
    else:
        raise RuntimeError(f"GUI did not connect to the core: {reply.stderr[:250]}")

    ini = f"""[Interface]
Address = 10.33.0.2/32
PrivateKey = {synthetic_key(120)}
S1 = 18
S2 = 29
S3 = 16
S4 = 20
HPK = {awg['header_protection_key']}
CPA = 24
[Peer]
PublicKey = {synthetic_key(160)}
Endpoint = 192.0.2.10:51820
AllowedIPs = 10.33.0.0/16
"""
    last = json.dumps({"config": ini, "mtu": "1336"})
    export = {"description": "Amnezia test", "containers": [{"container": "amnezia-awg", "awg": {"last_config": last}}]}
    raw = json.dumps(export).encode()
    link = "vpn://" + base64.urlsafe_b64encode(len(raw).to_bytes(4, "big") + zlib.compress(raw)).decode().rstrip("=")
    result = client("import", "--group", "1", "-", payload=link + "\n")
    if result.returncode:
        raise RuntimeError(f"Import failed: {result.stderr[:300]}")
    print("GUI reports a connected core, no TUN or system proxy. Imported compressed vpn:// via loopback.")


if args.mode == "stage":
    check_first_run()
if args.mode in ("stage", "seed"):
    db.parent.mkdir(exist_ok=True, parents=True)
    if db.exists():
        raise FileExistsError(db)
    with contextlib.closing(sqlite3.connect(db)) as connection:
        seed(connection)
if args.mode == "legacy":
    check_database(legacy=True)
    print("0.1.18 encrypted both test profiles before the upgrade")
if args.mode == "import":
    import_link()
if args.mode == "reopen":
    with tempfile.TemporaryDirectory() as directory:
        check_dump(pathlib.Path(directory) / "dump")
if args.mode in ("stage", "verify"):
    if args.mode == "verify":
        # First launch must have migrated the legacy DB before any explicit -appdata override.
        check_database()
    for run in (1, 2):
        with tempfile.TemporaryDirectory() as directory:
            check_dump(pathlib.Path(directory) / "dump")
        check_database()
    print("0.1.18 migration, DPAPI reopen, settings, group selection, WireGuard and AmneziaWG v3 OK")
