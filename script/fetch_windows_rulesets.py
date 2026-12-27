"""Collect the offline catalog from srslist.h and the upstream route presets."""
import concurrent.futures
import io
import pathlib
import random
import re
import sys
import time
import urllib.error
import urllib.request
import zipfile

root = pathlib.Path(__file__).resolve().parents[1]
stage = root / "deployment/windows-amd64"
catalog = (pathlib.Path(sys.argv[1]) / "srslist.h").read_text(encoding="utf-8")
mapping = dict(re.findall(r'\{"([a-zA-Z0-9_@.!-]+)",\s*"(https://raw\.githubusercontent\.com/[^"]+\.srs)"\}', catalog))
target = stage / "rulesets"
target.mkdir(parents=True, exist_ok=True)
presets = stage / "rule-sets"
presets.mkdir(parents=True, exist_ok=True)


def fetch(url):
    for attempt in range(6):
        try:
            with urllib.request.urlopen(url, timeout=60) as response:
                return response.read()
        except OSError as exc:
            if isinstance(exc, urllib.error.HTTPError) and exc.code not in (408, 429, 500, 502, 503, 504):
                raise
            if attempt == 5:
                raise
            # A busy backend may reject every request in a burst. Keep retries staggered.
            delay = 2 ** (attempt + 1) + random.random()
            if isinstance(exc, urllib.error.HTTPError):
                after = exc.headers.get("Retry-After", "")
                if after.isdecimal():
                    delay = max(delay, min(int(after), 60))
            time.sleep(delay)


def store_rule(name, data):
    if not data.startswith(b"SRS"):
        raise ValueError(f"Not an SRS rule set: {name}")
    (target / (name + ".srs")).write_bytes(data)


# Most of the catalog comes from the same branch. Read just its listed members.
prefix = "https://raw.githubusercontent.com/MetaCubeX/meta-rules-dat/sing/"
source = "96515f9ae379c7d22e6a0c6d09ce1c744dc73968"
with zipfile.ZipFile(io.BytesIO(fetch(f"https://codeload.github.com/MetaCubeX/meta-rules-dat/zip/{source}"))) as archive:
    folder = archive.namelist()[0]
    for name, url in mapping.items():
        if url.startswith(prefix):
            member = folder + url[len(prefix):]
            if member in archive.NameToInfo:
                store_rule(name, archive.read(member))

required = set(re.findall(r'"((?:geoip|geosite)-[^"]+)"',
                          (root / "src/database/entities/RouteProfile.cpp").read_text(encoding="utf-8")))
script = (root / "script/fetch_rulesets.sh").read_text(encoding="utf-8")
required.update(script.split("NAMES=(")[1].split(")")[0].split())
if required - mapping.keys():
    raise ValueError(f"Rules missing from catalog: {required - mapping.keys()}")


def fetch_other(item):
    name, url = item
    if url.startswith(prefix) and (target / (name + ".srs")).exists():
        return True
    try:
        store_rule(name, fetch(url))
        return True
    except (ValueError, OSError) as exc:
        if name in required:
            raise RuntimeError(f"Required rule {name} unavailable: {exc}") from exc
        print(f"::warning::Optional rule {name} unavailable: {exc}")
        return False


with concurrent.futures.ThreadPoolExecutor(max_workers=3) as pool:
    count = sum(pool.map(fetch_other, mapping.items()))
if count < 2000:
    raise ValueError(f"Incomplete catalog ({count} rule sets)")
for name in script.split("PROFILES=(")[1].split(")")[0].split():
    profile = fetch("https://raw.githubusercontent.com/throneproj/routeprofiles/36b5533e5192e329f863b50059ae3843318bd023/" + name)
    if not profile.startswith(b"throne://"):
        raise ValueError(f"Invalid routing preset: {name}")
    (presets / name).write_bytes(profile)
print(f"Collected {count}/{len(mapping)} rule sets, including all rules used by presets")
