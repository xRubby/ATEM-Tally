#!/usr/bin/env python3
"""Dashboard dei tally.

Manda un broadcast UDP (porta 9911): ogni tally risponde con il proprio stato.
Mostra tutto in una pagina web locale.

Uso:   python3 tally_dashboard.py
Poi si apre http://localhost:8080 (si apre da solo nel browser).
Serve solo Python 3, nessuna libreria da installare.
"""
import argparse
import ipaddress
import json
import os
import signal
import socket
import threading
import time
import webbrowser
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, urlparse

DISCOVERY_PORT = 9911
REQUEST = b"TALLY_DISCOVER"
POLL_EVERY = 1.0        # secondi tra un broadcast e il successivo
OFFLINE_AFTER = 4.5     # secondi senza risposta => offline
FLUSH_EVERY = 300       # secondi: aggiornamento su disco di "ultima volta online"
STORE = os.environ.get("TALLY_STORE") or os.path.join(os.path.dirname(os.path.abspath(__file__)), "tally_devices.json")

lock = threading.Lock()
devices = {}            # id (MAC) -> dati dell'ultimo stato ricevuto
extra = set()           # IP aggiunti a mano (se la rete blocca i broadcast)
dirty = False


# ---------- dati ----------
def norm(j, ip, seen):
    """Ripulisce un dizionario ricevuto (dalla rete o dal file salvato)."""
    if not isinstance(j, dict):
        return None
    did, cam = j.get("id"), j.get("camera")
    if not isinstance(did, str) or not isinstance(cam, int) or isinstance(cam, bool):
        return None

    def s(v, n=48):
        return str("" if v is None else v)[:n]

    def i(v, d=0):
        try:
            return int(v)
        except (TypeError, ValueError):
            return d

    return {"id": s(did, 32), "ip": s(ip, 15), "name": s(j.get("name")), "camera": cam,
            "tally": s(j.get("tally"), 8), "atem": bool(j.get("atem")), "rssi": i(j.get("rssi")),
            "source": s(j.get("source"), 20), "seen": seen}


def load_store():
    try:
        with open(STORE, encoding="utf-8") as f:
            data = json.load(f)
    except (OSError, ValueError):
        return
    for d in (data.get("devices") or {}).values():
        try:
            seen = float(d.get("seen", 0))
        except (TypeError, ValueError, AttributeError):
            seen = 0.0
        n = norm(d, d.get("ip", "") if isinstance(d, dict) else "", seen)
        if n:
            devices[n["id"]] = n
    for ip in data.get("extra") or []:
        try:
            extra.add(str(ipaddress.IPv4Address(ip)))
        except ValueError:
            pass


def save_store():
    global dirty
    with lock:
        keep = ("id", "ip", "name", "camera", "seen")      # niente rssi/tally: cambiano di continuo
        stored = {i: {k: d[k] for k in keep} for i, d in devices.items()}
        text = json.dumps({"devices": stored, "extra": sorted(extra)}, indent=1)
        dirty = False
    tmp = STORE + ".tmp"
    try:
        with open(tmp, "w", encoding="utf-8") as f:
            f.write(text)
        os.replace(tmp, STORE)
    except OSError:
        pass


def snapshot():
    now = time.time()
    with lock:
        out = []
        for d in devices.values():
            o = dict(d)
            o["online"] = (now - d["seen"]) <= OFFLINE_AFTER
            out.append(o)
    out.sort(key=lambda d: d["camera"])
    return out


# ---------- rete ----------
def local_broadcast():
    """Indirizzo di broadcast della rete locale (si assume una /24)."""
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        s.connect(("8.8.8.8", 80))          # nessun pacchetto inviato: serve solo per leggere l'IP locale
        ip = s.getsockname()[0]
    except OSError:
        return None
    finally:
        s.close()
    return ".".join(ip.split(".")[:3]) + ".255"


def discovery_loop(sock, targets):
    while True:
        with lock:
            dest = set(targets) | set(extra)
        for t in dest:
            try:
                sock.sendto(REQUEST, (t, DISCOVERY_PORT))
            except OSError:
                pass
        time.sleep(POLL_EVERY)


def receive_loop(sock):
    global dirty
    while True:
        try:
            data, (ip, _port) = sock.recvfrom(2048)
        except OSError:
            time.sleep(0.2)
            continue
        try:
            j = json.loads(data.decode("utf-8", "replace"))
        except ValueError:
            continue
        n = norm(j, ip, time.time())
        if n:
            with lock:
                old = devices.get(n["id"])
                devices[n["id"]] = n
                # si riscrive il file solo se cambia qualcosa di "permanente"
                if old is None or any(old[k] != n[k] for k in ("ip", "name", "camera")):
                    dirty = True


def saver_loop():
    """Scrive il file raramente: subito se cambia qualcosa di permanente (nuovo tally, IP, nome...),
    altrimenti al massimo ogni 5 minuti per aggiornare "ultima volta online"."""
    last = time.time()
    while True:
        time.sleep(5)
        now = time.time()
        if dirty or (now - last >= FLUSH_EVERY and any(d["online"] for d in snapshot())):
            save_store()
            last = now


# ---------- web ----------
PAGE = r"""<!DOCTYPE html>
<html lang="it"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Dashboard tally</title><style>
:root{--bg:#fff;--fg:#111;--card:#f2f2f2;--mut:#666}
@media(prefers-color-scheme:dark){:root{--bg:#111;--fg:#eee;--card:#222;--mut:#999}}
body{font-family:system-ui,sans-serif;background:var(--bg);color:var(--fg);margin:0;padding:16px;text-align:center}
h1{font-size:1.3em;margin:0 0 4px}
button{padding:8px 14px;font-size:.95em;margin:8px 0}
#grid{display:grid;grid-template-columns:repeat(auto-fill,minmax(210px,1fr));gap:12px;max-width:900px;margin:16px auto}
.card{background:var(--card);border-radius:10px;padding:12px}
.card.offl{opacity:.55}
.num{width:56px;height:56px;border-radius:8px;margin:0 auto 8px;font-size:28px;font-weight:700;line-height:56px;color:#fff;background:#555}
.num.pgm{background:#d00}
.num.pvw{background:#0a0}
.nm{font-weight:600;margin-bottom:2px}
.sm{font-size:.85em;color:var(--mut);margin-top:2px}
.empty{grid-column:1/-1;margin:40px 0}
.dot{display:inline-block;width:9px;height:9px;border-radius:50%;margin-right:5px;background:#888}
.dot.on{background:#0c0}
a{color:inherit}
</style></head><body>
<h1>Tutti i tally</h1>
<div class="sm" id="sum"></div>
<button id="ba">Aggiungi per IP</button>
<div id="grid"></div>
<script>
var grid=document.getElementById('grid'),sum=document.getElementById('sum');
function esc(s){return String(s==null?'':s).replace(/[&<>"']/g,function(c){return '&#'+c.charCodeAt(0)+';'})}
function when(ts){return ts?new Date(ts*1000).toLocaleString('it-IT',{day:'2-digit',month:'2-digit',hour:'2-digit',minute:'2-digit'}):'mai'}

function render(list){
  var on=0,h='';
  list.forEach(function(d){
    if(d.online)on++;
    var st=d.online?d.tally:'';
    h+='<div class="card'+(d.online?'':' offl')+'">'+
      '<div class="num '+(st==='pgm'?'pgm':st==='pvw'?'pvw':'')+'">'+esc(d.camera)+'</div>'+
      '<div class="nm">'+esc(d.name||('Camera '+d.camera))+'</div>'+
      '<div class="sm"><span class="dot'+(d.online?' on':'')+'"></span>'+(d.online?'online':'offline')+' · '+esc(d.ip)+'</div>';
    if(d.online){
      h+='<div class="sm">WiFi '+esc(d.rssi)+' dBm · ATEM '+(d.atem?'ok':'no')+'</div>'+
         '<div class="sm">sorgente '+esc(d.source)+'</div>';
    }else{
      h+='<div class="sm">ultima volta online: '+esc(when(d.seen))+'</div>'+
         '<div class="sm"><a href="#" data-rm="'+esc(d.id)+'">Rimuovi dall’elenco</a></div>';
    }
    h+='<div class="sm"><a href="http://'+esc(d.ip)+'/" target="_blank">Impostazioni</a></div></div>';
  });
  grid.innerHTML=h||'<p class="sm empty">Nessun tally trovato (ancora). Se la rete blocca i broadcast, usa “Aggiungi per IP”.</p>';
  sum.textContent=on+' online su '+list.length;
}

function tick(){
  fetch('/api/devices',{cache:'no-store'}).then(function(r){return r.json()}).then(render)
    .catch(function(){sum.textContent='Impossibile contattare lo script: è ancora in esecuzione?'});
}

document.getElementById('ba').onclick=function(){
  var ip=(prompt('IP del tally:')||'').trim();
  if(!ip)return;
  fetch('/api/add?ip='+encodeURIComponent(ip),{method:'POST'}).then(function(r){
    if(!r.ok)alert('IP non valido.');
    tick();
  });
};

grid.onclick=function(e){
  var id=e.target.getAttribute&&e.target.getAttribute('data-rm');
  if(!id)return;
  e.preventDefault();
  if(confirm('Rimuovere questo tally dall’elenco?'))
    fetch('/api/remove?id='+encodeURIComponent(id),{method:'POST'}).then(tick);
};

tick();
setInterval(tick,1000);
</script></body></html>
"""


class Handler(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def _send(self, code, body, ctype):
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        path = urlparse(self.path).path
        if path == "/":
            self._send(200, PAGE.encode("utf-8"), "text/html; charset=utf-8")
        elif path == "/api/devices":
            self._send(200, json.dumps(snapshot()).encode("utf-8"), "application/json")
        else:
            self._send(404, b"not found", "text/plain")

    def do_POST(self):
        global dirty
        u = urlparse(self.path)
        q = parse_qs(u.query)
        if u.path == "/api/remove":
            did = q.get("id", [""])[0]
            with lock:
                devices.pop(did, None)
                dirty = True
            self._send(200, b'{"ok":true}', "application/json")
        elif u.path == "/api/add":
            try:
                ip = str(ipaddress.IPv4Address(q.get("ip", [""])[0].strip()))
            except ValueError:
                self._send(400, b'{"ok":false}', "application/json")
                return
            with lock:
                extra.add(ip)
                dirty = True
            self._send(200, b'{"ok":true}', "application/json")
        else:
            self._send(404, b"not found", "text/plain")


def main():
    ap = argparse.ArgumentParser(description="Dashboard dei tally (discovery via broadcast UDP)")
    ap.add_argument("--port", type=int, default=8080, help="porta della pagina web (default 8080)")
    ap.add_argument("--host", default="127.0.0.1",
                    help="indirizzo su cui ascolta la pagina; usa 0.0.0.0 per aprirla anche da telefono")
    ap.add_argument("--broadcast", action="append",
                    help="indirizzo di broadcast da usare (es. 192.168.1.255); si puo' ripetere")
    ap.add_argument("--no-browser", action="store_true", help="non aprire il browser da solo")
    args = ap.parse_args()

    load_store()

    def _stop(signum, frame):            # "docker stop" manda SIGTERM: lo trattiamo come Ctrl+C
        raise KeyboardInterrupt
    signal.signal(signal.SIGTERM, _stop)

    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
    sock.bind(("", 0))

    targets = set(args.broadcast or ["255.255.255.255"])
    lb = local_broadcast()
    if lb:
        targets.add(lb)

    for fn, a in ((receive_loop, (sock,)), (discovery_loop, (sock, targets)), (saver_loop, ())):
        threading.Thread(target=fn, args=a, daemon=True).start()

    server = ThreadingHTTPServer((args.host, args.port), Handler)
    url = "http://localhost:%d" % args.port
    print("Dashboard tally su %s   (Ctrl+C per uscire)" % url)
    print("Broadcast verso:", ", ".join(sorted(targets)))
    if not args.no_browser:
        webbrowser.open(url)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        save_store()


if __name__ == "__main__":
    main()