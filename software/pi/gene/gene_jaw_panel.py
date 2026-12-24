"""Bench panel for Gene's jaw: a little web page to open/close it and set torque, served from the Pi.

It owns the Dynamixel bus while it runs, so it stops gene-jaw (Gene's talking jaw) on start; the page's
"Give jaw back to Gene" button torque-releases, restarts gene-jaw and exits. A single control thread touches
the bus; the HTTP handlers only read/write shared state.

Behaviour (as asked 2026-12-13):
  - Open at any percent  -> torque ON, held at the set current.
  - Fully closed (0%)    -> torque OFF to rest, BUT if the jaw sags open (head picked up) past SAG_ON degrees
                            it turns the motor back on to pull it closed, holds briefly, then relaxes again.
                            Turn that off with the "sag-hold" switch and 0% is fully limp.

Run:  GENE_JAW_SIGN=1 ~/gene/venv/bin/python gene_jaw_panel.py        (port 8088)
"""
import json, os, threading, time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import urlparse, parse_qs

import gene_jaw as gj

PORT = 8088
FULL_DEG = 48.0        # 100% on the slider
MAX_DEG = 52.0         # hard clamp, never past this
SAG_ON = 3.0           # deg the closed jaw may sag before the motor pulls it shut
SAG_OFF = 1.0          # deg it must be back under to call it closed again
HOLD_DWELL = 2.0       # s to keep holding closed after a sag catch, so it doesn't chatter
Z, S, TPD = gj.ZERO, gj.SIGN, gj.TICKS_PER_DEG

state = {"pct": 0.0, "torque": 1200, "saghold": True, "quit": False}
tele = {"deg": 0.0, "pct": 0.0, "cur": {}, "volt": {}, "err": {}, "torque_on": False, "mode": "closed", "ok": False}
lock = threading.Lock()


def ticks(deg):
    deg = max(0.0, min(MAX_DEG, deg))
    return int(round(Z + S * deg * TPD))


def control():
    bus = None
    torque_on = applied_cur = last_goal = None
    engaged = False
    held_at = 0.0

    def tq(on):
        nonlocal torque_on
        if torque_on != on:
            for i in gj.IDS:
                bus.write(i, 64, 1 if on else 0, 1)
            torque_on = on

    def cur(mA):
        nonlocal applied_cur
        if applied_cur != mA:
            for i in gj.IDS:
                bus.write(i, 102, int(mA), 2)
            applied_cur = mA

    def goal(deg):
        nonlocal last_goal
        t = ticks(deg)
        if last_goal != t:
            bus.sync_goal(t); last_goal = t

    while not state["quit"]:
        if bus is None:
            port = gj.find_port()
            if not port:
                tele["ok"] = False; time.sleep(1); continue
            try:
                bus = gj.Bus(port)
                found = [i for i in gj.IDS if bus.ping(i) or bus.ping(i)]
                for i in found:                      # current-based position mode, torque off for the mode write
                    bus.write(i, 64, 0, 1); bus.write(i, 11, 5, 1)
                    bus.write(i, 102, state["torque"], 2); bus.write(i, 108, 0, 4); bus.write(i, 112, 0, 4)
                    gj.set_gains(bus, i)
                torque_on = False; applied_cur = state["torque"]; last_goal = None
            except Exception:
                bus = None; time.sleep(1); continue

        with lock:
            pct = state["pct"]; torque = state["torque"]; saghold = state["saghold"]
        target = max(0.0, min(MAX_DEG, pct / 100.0 * FULL_DEG))
        try:
            pos2 = bus.read(2, 132, 4)
            actual = (pos2 - Z) / TPD * S if pos2 is not None else tele["deg"]
            now = time.time()
            if target <= 0.5:                        # closed
                if not saghold:
                    tq(False); engaged = False; mode = "closed (limp)"
                elif actual > SAG_ON or (engaged and now - held_at < HOLD_DWELL):
                    tq(True); cur(torque); goal(0.0)
                    if actual > SAG_ON:
                        held_at = now
                    engaged = True; mode = "holding closed (sag)"
                elif actual < SAG_OFF:
                    tq(False); engaged = False; mode = "closed (resting)"
                else:
                    mode = "closed (resting)" if not engaged else "holding closed (sag)"
            else:                                    # open
                tq(True); cur(torque); goal(target); engaged = False
                mode = f"open {pct:.0f}%"

            def sc(v):
                return (v - 65536) if (v and v > 32767) else (v or 0)
            tele.update(deg=round(actual, 1), pct=round(max(0.0, actual) / FULL_DEG * 100, 0),
                        cur={i: sc(bus.read(i, 126, 2)) for i in gj.IDS},
                        volt={i: (bus.read(i, 144, 2) or 0) / 10 for i in gj.IDS},
                        err={i: bus.read(i, 70, 1) for i in gj.IDS},
                        pos={i: bus.read(i, 132, 4) for i in gj.IDS},
                        torque_on=bool(torque_on), mode=mode, ok=True)
            bad = {i: e for i, e in tele["err"].items() if e}
            if bad:                                  # overload etc: servo cut its torque; reboot clears it
                print("jaw panel: hardware alarm", bad, "- rebooting servos", flush=True)
                tele["mode"] = f"alarm {bad} - recovering"
                for i in bad:
                    bus.s.write(gj.packet(i, 0x08)); time.sleep(0.5)
                bus.close(); bus = None; time.sleep(0.5); continue   # re-setup: mode, current, gains
        except Exception:
            try:
                bus.close()
            except Exception:
                pass
            bus = None; tele["ok"] = False; time.sleep(0.5); continue
        time.sleep(0.05)

    # quitting: release and hand back to Gene
    try:
        if bus:
            for i in gj.IDS:
                bus.write(i, 64, 0, 1)
            bus.close()
    except Exception:
        pass
    os.system("systemctl --user start gene-jaw")


PAGE = """<!doctype html><html><head><meta charset=utf-8>
<meta name=viewport content="width=device-width,initial-scale=1,maximum-scale=1">
<title>Gene Jaw</title><style>
*{box-sizing:border-box;-webkit-tap-highlight-color:transparent}
body{margin:0;font:16px/1.4 system-ui,sans-serif;background:#0d0f13;color:#e7ecf3;padding:18px;max-width:560px;margin:auto}
h1{font-size:19px;margin:4px 0 14px;color:#9fb2c9;font-weight:600}
.card{background:#161a21;border:1px solid #232834;border-radius:14px;padding:16px;margin-bottom:14px}
.row{display:flex;align-items:center;justify-content:space-between;gap:12px;margin:10px 0}
label{color:#9fb2c9;font-size:14px}
.big{font-size:34px;font-weight:700;letter-spacing:.5px}
input[type=range]{width:100%;height:38px;accent-color:#4f9dff}
.val{font-variant-numeric:tabular-nums;font-weight:600;min-width:62px;text-align:right}
button{border:0;border-radius:11px;padding:15px;font-size:16px;font-weight:600;color:#fff;cursor:pointer;flex:1}
.open{background:#2e7d32}.close{background:#394150}.gene{background:#6a4bb3;width:100%;margin-top:4px}
.btns{display:flex;gap:10px}
.jaw{height:74px;border-radius:12px;background:#10141b;border:1px solid #232834;position:relative;overflow:hidden;margin:6px 0 2px}
.jawfill{position:absolute;left:0;right:0;bottom:0;background:linear-gradient(#2e7d32,#1b5e20);transition:height .12s}
.stat{display:grid;grid-template-columns:1fr 1fr;gap:6px 14px;font-size:13px;color:#9fb2c9}
.stat b{color:#e7ecf3;font-weight:600;font-variant-numeric:tabular-nums}
.sw{display:flex;align-items:center;gap:8px}
.dot{width:9px;height:9px;border-radius:50%;background:#555;display:inline-block}
.on{background:#43d17a}.warn{color:#ffb454}
</style></head><body>
<h1>Gene — jaw bench panel</h1>
<div class=card>
 <div class=jaw><div class=jawfill id=jf style=height:0></div></div>
 <div class=row><span class=big id=degv>0&deg;</span><span class=big style=color:#4f9dff id=pctv>0%</span></div>
 <div class=row><input type=range id=pos min=0 max=100 step=1 value=0></div>
 <div class=btns><button class=open id=openb>Open</button><button class=close id=closeb>Close</button></div>
</div>
<div class=card>
 <div class=row><label>Torque (current cap)</label><span class=val id=tqv>1200 mA</span></div>
 <input type=range id=tq min=200 max=1250 step=50 value=1200>
 <div class=row style=margin-top:14px><label>Sag-hold when closed</label>
   <span class=sw><input type=checkbox id=sag checked><span id=sagt>on</span></span></div>
 <div style=font-size:12px;color:#6b7686;margin-top:4px>Closed rests with the motor off, but pulls shut if the jaw sags open (head picked up).</div>
</div>
<div class=card>
 <div class=stat>
  <div>state <b id=mode>-</b></div><div>torque <b id=ton><span class="dot" id=tdot></span></b></div>
  <div>motor 1 <b id=c1>-</b></div><div>motor 2 <b id=c2>-</b></div>
  <div>volts <b id=volt>-</b></div><div>fault <b id=err>-</b></div>
 </div>
</div>
<button class=gene id=geneb>Give jaw back to Gene (restart gene-jaw)</button>
<script>
const $=id=>document.getElementById(id);
let pct=0,tq=1200,sag=true,busy=false;
function send(){busy=true;fetch(`/set?pct=${pct}&torque=${tq}&sag=${sag?1:0}`).finally(()=>busy=false);}
$('pos').oninput=e=>{pct=+e.target.value;$('pctv').textContent=pct+'%';send();};
$('tq').oninput=e=>{tq=+e.target.value;$('tqv').textContent=tq+' mA';send();};
$('sag').onchange=e=>{sag=e.target.checked;$('sagt').textContent=sag?'on':'off';send();};
$('openb').onclick=()=>{pct=100;$('pos').value=100;$('pctv').textContent='100%';send();};
$('closeb').onclick=()=>{pct=0;$('pos').value=0;$('pctv').textContent='0%';send();};
$('geneb').onclick=()=>{if(confirm('Hand the jaw back to Gene and close this panel?'))fetch('/release').then(()=>{document.body.innerHTML='<h1>Jaw handed back to Gene. You can close this tab.</h1>';});};
async function poll(){try{const r=await fetch('/status');const s=await r.json();
 $('degv').innerHTML=s.deg.toFixed(0)+'&deg;';
 $('jf').style.height=Math.max(0,Math.min(100,s.pct))+'%';
 $('mode').textContent=s.mode; $('tdot').className='dot'+(s.torque_on?' on':'');
 $('ton').innerHTML='<span class="dot'+(s.torque_on?' on':'')+'"></span>'+(s.torque_on?'on':'off');
 const c=s.cur||{},v=s.volt||{},er=s.err||{};
 $('c1').textContent=(c[1]??'-')+' mA'; $('c2').textContent=(c[2]??'-')+' mA';
 const vv=Object.values(v); $('volt').innerHTML=vv.map(x=>x.toFixed(1)).join(' / ')+' V'+(vv.some(x=>x&&x<4.3)?' <span class=warn>low</span>':'');
 const bad=Object.values(er).some(x=>x); $('err').innerHTML=bad?'<span class=warn>'+JSON.stringify(er)+'</span>':'none';
}catch(e){$('mode').textContent='no link';}}
setInterval(poll,300);poll();
</script></body></html>"""


class H(BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def _send(self, code, body, ctype="text/html"):
        b = body.encode() if isinstance(body, str) else body
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(b)))
        self.end_headers()
        self.wfile.write(b)

    def do_GET(self):
        u = urlparse(self.path)
        if u.path == "/":
            self._send(200, PAGE)
        elif u.path == "/status":
            self._send(200, json.dumps(tele), "application/json")
        elif u.path == "/set":
            q = parse_qs(u.query)
            with lock:
                if "pct" in q:
                    state["pct"] = max(0.0, min(100.0, float(q["pct"][0])))
                if "torque" in q:
                    state["torque"] = max(150, min(1250, int(float(q["torque"][0]))))
                if "sag" in q:
                    state["saghold"] = q["sag"][0] == "1"
            self._send(200, json.dumps({"ok": True}), "application/json")
        elif u.path == "/release":
            self._send(200, json.dumps({"ok": True}), "application/json")
            state["quit"] = True
        else:
            self._send(404, "no")


def main():
    threading.Thread(target=control, daemon=True).start()
    srv = ThreadingHTTPServer(("0.0.0.0", PORT), H)
    print(f"jaw panel on http://0.0.0.0:{PORT}  (sign {S}, 100%={FULL_DEG:.0f} deg)", flush=True)
    try:
        while not state["quit"]:
            srv.handle_request()
    finally:
        time.sleep(0.3)


if __name__ == "__main__":
    main()
