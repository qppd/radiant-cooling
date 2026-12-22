# Verify the gateway control-node SSE event shapes that the RadiantCoolingMonitor
# firmware must handle. Run from anywhere:  python control-stream-sse-check.py
#
# It opens the control node's SSE stream exactly the way FirebaseClient does
# (plain REST GET <path>.json?auth=... + "Accept: text/event-stream", NO ns=1),
# writes the same payloads the Flutter app produces (single-key update,
# multi-key update, leaf PUT) and prints the raw event: / data: lines, so you
# can confirm the gateway's onControlStream() receives them.
#
# Credentials are read from the project (no secrets hardcoded here):
#   - API key  from src/app/RadiantCooling/lib/firebase_options.dart
#   - user email/password from src/esp/RadiantCoolingMonitor/firebase_credentials.h
#
# The script RESTORES the control node to its pre-test values at the end.

import json
import re
import subprocess
import sys
import threading
import time
import urllib.request

ROOT = None
for cand in (
    r"C:\Users\sajed\OneDrive\Desktop\ALLPROJECTS\FINISHED PROJECTS\radiant-cooling",
):
    import os
    if os.path.isdir(cand):
        ROOT = cand
        break
if not ROOT:
    sys.exit("Set ROOT to the radiant-cooling project root before running.")

# --- read app API key ---
opt = open(ROOT + r"\src\app\RadiantCooling\lib\firebase_options.dart").read()
key = re.search(r"apiKey: '([^']+)'", opt).group(1)

# --- read DB user credentials (firmware credentials file) ---
cred = open(ROOT + r"\src\esp\RadiantCoolingMonitor\firebase_credentials.h").read()
email = re.search(r'#define USER_EMAIL "([^"]+)"', cred).group(1)
password = re.search(r'#define USER_PASSWORD "([^"]+)"', cred).group(1)
db_url = re.search(r'#define DATABASE_URL "([^"]+)"', cred).group(1).rstrip("/")

resp = subprocess.run(
    ["curl", "-s", "-X", "POST",
     "https://www.googleapis.com/identitytoolkit/v3/relyingparty/verifyPassword?key=" + key,
     "-H", "Content-Type: application/json",
     "-d", json.dumps({"email": email, "password": password, "returnSecureToken": True})],
    capture_output=True, text=True, timeout=30).stdout
token = re.search(r'"idToken"\s*:\s*"([^"]+)"', resp)
if not token:
    sys.exit("Firebase user auth failed:\n" + resp[:300])
idt = token.group(1)

CTRL = db_url + "/radiant/devices/RADIANT-001/control"


def write(path, method, body):
    url = path + ".json?auth=" + idt
    data = json.dumps(body) if isinstance(body, (dict, list, str)) else body
    req = urllib.request.Request(url, data=data.encode(), method=method,
                                 headers={"Content-Type": "application/json"})
    with urllib.request.urlopen(req) as r:
        print(f"[WRITE] {method} {path.split('RADIANT-001/')[-1] or '(control root)'}: {data} -> HTTP {r.status}")


events = []
started = []


def streamer():
    # Exactly what FirebaseClient sends: plain REST GET + Accept: text/event-stream
    url = CTRL + ".json?auth=" + idt
    req = urllib.request.Request(url, headers={"Accept": "text/event-stream"})
    try:
        with urllib.request.urlopen(req, timeout=35) as r:
            started.append(r.status)
            while True:
                line = r.readline()
                if not line:
                    break
                t = line.decode("utf-8", "replace").rstrip()
                if t:
                    events.append(t)
    except Exception as e:
        events.append("STREAM_ERROR: " + str(e))


# capture pre-test state for restoration
def get():
    with urllib.request.urlopen(CTRL + ".json?auth=" + idt) as r:
        return json.load(r)


pre = get()
print("control node before test:", json.dumps(pre))

t = threading.Thread(target=streamer, daemon=True)
t.start()
time.sleep(5)

write(CTRL, "PATCH", {"compressor": "off"})                 # app setCompressor(false)
time.sleep(4)
write(CTRL, "PATCH", {"mode": "manual", "compressor": "on",
                      "outgoing_pump": "on", "dehumidifier": "on"})  # app enterManualMode
time.sleep(4)
write(CTRL + "/mode", "PUT", '"auto"')                      # app setMode
time.sleep(4)
time.sleep(1)

print("\n=== stream opened? ===", "HTTP " + str(started[0]) if started else "FAILED")
print("\n=== RAW SSE LINES (what gateway controlStreamCallback receives) ===")
for line in events:
    print(line)

# restore pre-test state
restore = {k: v for k, v in pre.items()}
if restore:
    write(CTRL, "PATCH", restore)
    print("\ncontrol node restored to:", json.dumps(get()))
