"""Runs the real service against a made-up hwmon tree. Touches no hardware."""
import atexit, json, os, pathlib, signal, subprocess, sys, tempfile, time

here = pathlib.Path(__file__).parent
tmp = pathlib.Path(tempfile.mkdtemp())
fan, cpu = tmp / "hwmon0", tmp / "hwmon1"
fan.mkdir(); cpu.mkdir()
(cpu / "name").write_text("k10temp"); (cpu / "temp1_input").write_text("50000")
(fan / "name").write_text("nct6687")
for n, label in enumerate(["CPU Fan", "Pump Fan", "System Fan #1"], 1):
    (fan / f"fan{n}_label").write_text(label); (fan / f"fan{n}_input").write_text("1500")
    (fan / f"pwm{n}").write_text("128"); (fan / f"pwm{n}_enable").write_text("2")
(fan / "pwm1").write_text("77")
env = dict(os.environ, PUMP_SYSFS=str(tmp), PUMP_SOCKET=str(tmp / "s"), PUMP_STATE=str(tmp / "c.json"),
           QT_QPA_PLATFORM="offscreen")
app = str(here / "pump-control")


def start():
    p = subprocess.Popen([app, "daemon"], env=env, stderr=subprocess.DEVNULL)
    atexit.register(p.kill)
    for _ in range(50):
        if (tmp / "s").exists(): break
        time.sleep(.05)
    time.sleep(.2)
    return p


def run(*args, ok=True):
    r = subprocess.run([app, *args], env=env, capture_output=True, text=True)
    assert (r.returncode == 0) == ok, (args, r)
    return r.stdout + r.stderr


def get(name): return (fan / name).read_text()
def heat(c): (cpu / "temp1_input").write_text(str(int(c * 1000))); time.sleep(1.3)


p = start()
assert "without fan control" in run("status", ok=False)          # read-only driver is recognised
(fan / "fan_control_watchdog").write_text("0"); time.sleep(1.3)
assert "BIOS control" in run("status")
assert get("pwm2") == "128", "the default must not write"

run("fixed", "60")
assert get("pwm2") == "153" and get("fan_control_watchdog") == "15"
assert get("pwm1") == "77"
assert "from 30 to 100" in run("fixed", "10", ok=False)
assert "does not exist" in run("header", "7", ok=False)
assert "must rise" in run("curve", "60:80", "50:90", ok=False)
assert get("pwm2") == "153"

heat(93); assert get("pwm2") == "255"                             # overheat override
heat(88); assert get("pwm2") == "255"                             # holds until 85
heat(80); assert get("pwm2") == "153"
(cpu / "temp1_input").write_text("junk"); time.sleep(1.3)
assert get("pwm2") == "255"                                       # sensor lost
heat(50); assert get("pwm2") == "153"
(fan / "fan2_input").write_text("0"); time.sleep(6.5)
assert get("pwm2") == "255"                                       # stalled
(fan / "fan2_input").write_text("1500"); time.sleep(1.3)

(fan / "pwm2").chmod(0o444); time.sleep(.1)
assert "Permission" in run("fixed", "70", ok=False)               # failed write: lease must run out
(fan / "fan_control_watchdog").write_text("9"); time.sleep(2.5)
assert get("fan_control_watchdog") == "9"
(fan / "pwm2").chmod(0o644); time.sleep(1.3)
assert get("fan_control_watchdog") == "15"

run("curve", "40:50", "60:70", "80:100")
assert get("pwm2") == "153"
heat(70); assert get("pwm2") == str(round(85 * 2.55)), get("pwm2")
heat(40); assert int(get("pwm2")) > 200                           # falls gradually

(fan / "pwm2_enable").write_text("1")
run("header", "1")
assert get("pwm2_enable") == "2" and get("pwm1") == "128"         # old header handed back
run("header", "2")
if len(sys.argv) > 1:                                             # Cachy Pulse's page test, with this service behind it
    subprocess.run(sys.argv[1:], env=dict(env, CACHY_PULSE_PLUGINS=str(here)), check=True, timeout=90)
    assert json.loads((tmp / "c.json").read_text())["mode"] == "curve", "opening the page changed settings"

(fan / "pwm2_enable").write_text("1")
p.send_signal(signal.SIGTERM); assert p.wait(5) == 0
assert get("pwm2_enable") == "2" and get("fan_control_watchdog") == "0"
assert not (tmp / "s").exists()
p = start()
assert "curve" in run("status")                                   # settings survive a restart
p.terminate(); p.wait(5)
print("all checks passed")
