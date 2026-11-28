#!/usr/bin/env python3
"""Benchmark an ESP32 SIM-on-hardware Copter build over MAVLink.

  run:      reset, then phases idle (PERF reports only), stress (an unrelated parameter is rewritten every
            0.5 s so Storage writes flash) and, with --fly N, an armed GUIDED flight around a 50 m square at
            20 m. @SYS/tasks.txt is fetched at the end of each phase. JSON summary on stdout and in --out.
  cruise:   reset, take off and fly straight at 10 m/s, then disconnect with telemetry streams stopped and
            leave the copter flying: a steady load for esp32_jtag.py profile/perfmon.
  compare:  for each built board: flash, run, cruise, perfmon (S3 only); one summary table at the end.
  lockup:   take off, hang the main loop via the MAVLink crash trigger, and report the watchdog reboot.

  esp32_bench.py --port /dev/cu.usbmodem21101 run --fly 150 --out bench.json
  esp32_bench.py --port /dev/cu.usbmodem21101 compare esp32s3plane --rates 50,100,200 --outdir results/

Needs FS_THR_ENABLE 0 once per fresh storage (there is no RC); the script sets it.

AP_FLAKE8_CLEAN
"""

import argparse
import contextlib
import io
import json
import os
import re
import statistics
import subprocess
import threading
import time

from pymavlink import mavutil
from pymavlink.mavftp import MAVFTP

import esp32_env
import esp32_jtag

PERF_RE = re.compile(r"PERF: (\d+)/(\d+) \[(\d+):(\d+)\] F=(\d+)Hz sd=(\d+) Ex=(\d+)")
STRESS_PARAM = ("FLTMODE6", 0, 2)  # read only from an RC switch, and there is no RC
CRUISE_TARGET_M = 3000


def connect(port, do_reset=True):
    """Optionally reset, connect, and wait until the firmware reports STANDBY (arming earlier is refused)."""
    if do_reset:
        esp32_env.reset(port)
        time.sleep(2)
    m = mavutil.mavlink_connection(port, baud=115200)
    end = time.time() + 60
    while time.time() < end:
        hb = m.recv_match(type="HEARTBEAT", blocking=True, timeout=5)
        if hb is not None and hb.system_status >= mavutil.mavlink.MAV_STATE_STANDBY:
            m.target_system, m.target_component = hb.get_srcSystem(), hb.get_srcComponent()
            m.vehicle_type = hb.type
            return m, hb
    raise SystemExit("no heartbeat with STANDBY status within 60 s")


class LogClient:
    """Act as the MAVLink log receiver, so AP_Logger_MAVLink logs as it would to a GCS: request the start,
    then acknowledge every REMOTE_LOG_DATA_BLOCK from a message hook (so waits elsewhere don't starve it).
    Blocks are counted, not stored."""

    START, STOP, ACK = 2147483646, 2147483645, 1

    def __init__(self, m):
        self.m, self.blocks = m, 0
        m.message_hooks.append(self.hook)
        m.log_client = self  # start_flight re-sends the start: it is ignored until the logger has initialised

    def send(self, seqno):
        self.m.mav.remote_log_block_status_send(self.m.target_system, self.m.target_component, seqno, self.ACK)

    def hook(self, _conn, msg):
        if msg.get_type() == "REMOTE_LOG_DATA_BLOCK":
            self.blocks += 1
            self.send(msg.seqno)

    def start(self):
        self.send(self.START)

    def stop(self):
        self.send(self.STOP)
        self.m.message_hooks.remove(self.hook)


def streams(m, rate):
    m.mav.request_data_stream_send(m.target_system, m.target_component, mavutil.mavlink.MAV_DATA_STREAM_ALL,
                                   rate, 1 if rate else 0)


def set_param(m, name, value, timeout=5.0):
    m.mav.param_set_send(m.target_system, m.target_component, name.encode(), float(value),
                         mavutil.mavlink.MAV_PARAM_TYPE_REAL32)
    end = time.time() + timeout
    while time.time() < end:
        msg = m.recv_match(type="PARAM_VALUE", blocking=True, timeout=0.5)
        if msg is not None and msg.param_id == name:
            return msg.param_value
    raise RuntimeError(f"no PARAM_VALUE for {name}")


def get_param(m, name, timeout=5.0):
    m.mav.param_request_read_send(m.target_system, m.target_component, name.encode(), -1)
    end = time.time() + timeout
    while time.time() < end:
        msg = m.recv_match(type="PARAM_VALUE", blocking=True, timeout=0.5)
        if msg is not None and msg.param_id == name:
            return msg.param_value
    raise RuntimeError(f"no PARAM_VALUE for {name}")


class TextJoiner:
    """Reassemble STATUSTEXT messages that MAVLink 2 splits into 50-character chunks (same nonzero id)."""

    def __init__(self):
        self.parts = {}

    def add(self, msg):
        text = msg.text
        msg_id = getattr(msg, "id", 0)
        if not msg_id:
            return text
        self.parts.setdefault(msg_id, []).append(text)
        if len(text) < 50:  # the last chunk is shorter than a full one
            return "".join(self.parts.pop(msg_id))
        return None


def collect(m, seconds, stress_param=None, waypoints=None):
    """Gather PERF, SYS_STATUS load and MEMINFO for a period; optionally rewrite a param every 0.5 s
    or send the next waypoint every 8 s."""
    perf, load, freemem, texts = [], [], [], []
    joiner = TextJoiner()
    end = time.time() + seconds
    next_write, toggle, next_wp = time.time(), 0, time.time()
    while time.time() < end:
        if waypoints is not None and time.time() >= next_wp:
            next(waypoints)()
            next_wp = time.time() + 8
        if stress_param and time.time() >= next_write:
            name, a, b = stress_param
            toggle ^= 1
            m.mav.param_set_send(m.target_system, m.target_component, name.encode(),
                                 float(a if toggle else b), mavutil.mavlink.MAV_PARAM_TYPE_REAL32)
            next_write = time.time() + 0.5
        msg = m.recv_match(type=["STATUSTEXT", "SYS_STATUS", "MEMINFO"], blocking=True, timeout=0.5)
        if msg is None:
            continue
        t = msg.get_type()
        if t == "STATUSTEXT":
            text = joiner.add(msg)
            if text is None:
                continue
            texts.append(text)
            p = PERF_RE.search(text)
            if p:
                keys = ("long", "loops", "max_us", "min_us", "rate_hz", "sd_us", "extra_us")
                perf.append(dict(zip(keys, map(int, p.groups()))))
        elif t == "SYS_STATUS":
            load.append(msg.load / 10.0)
        elif t == "MEMINFO":
            freemem.append(getattr(msg, "freemem32", 0) or msg.freemem)
    return {
        "perf": perf,
        "load_pct_mean": round(statistics.mean(load), 1) if load else None,
        "load_pct_max": max(load) if load else None,
        "freemem_min": min(freemem) if freemem else None,
        "statustext": texts,
    }


def command(m, cmd, *params, timeout=5.0):
    p = list(params) + [0] * (7 - len(params))
    m.mav.command_long_send(m.target_system, m.target_component, cmd, 0, *p)
    end = time.time() + timeout
    while time.time() < end:
        ack = m.recv_match(type="COMMAND_ACK", blocking=True, timeout=0.5)
        if ack is not None and ack.command == cmd:
            return ack.result
    return None


def target(m, north, east):
    m.mav.set_position_target_local_ned_send(0, m.target_system, m.target_component,
                                             mavutil.mavlink.MAV_FRAME_LOCAL_NED, 0b110111111000,
                                             north, east, -20, 0, 0, 0, 0, 0, 0, 0, 0)


def is_plane(m):
    return getattr(m, "vehicle_type", None) == mavutil.mavlink.MAV_TYPE_FIXED_WING


def no_throttle_failsafe(m):
    """There is no RC on most bench boards: turn the vehicle's throttle failsafe off."""
    set_param(m, "THR_FAILSAFE" if is_plane(m) else "FS_THR_ENABLE", 0)


def start_plane_flight(m, alt=50):
    """TAKEOFF mode with a force-arm, then LOITER round home once near alt (TKOFF_ALT defaults to 50 m)."""
    m.set_mode(m.mode_mapping()["TAKEOFF"])
    end = time.time() + 120
    while True:
        if getattr(m, "log_client", None):
            m.log_client.start()
        res = command(m, mavutil.mavlink.MAV_CMD_COMPONENT_ARM_DISARM, 1, 21196)
        if res == mavutil.mavlink.MAV_RESULT_ACCEPTED:
            break
        if time.time() > end:
            raise SystemExit(f"arming not accepted within 120 s (last result {res})")
        time.sleep(3)
    end = time.time() + 120
    while time.time() < end:
        msg = m.recv_match(type="GLOBAL_POSITION_INT", blocking=True, timeout=1)
        if msg is not None and msg.relative_alt > alt * 800:
            m.set_mode(m.mode_mapping()["LOITER"])
            time.sleep(3)
            return
    raise SystemExit("plane takeoff did not reach altitude")


def start_flight(m, alt=20):
    """GUIDED, force-arm and take off; returns once the copter is near alt and has left the takeoff sub-mode.
    A plane takes off in TAKEOFF mode and then loiters instead."""
    if is_plane(m):
        start_plane_flight(m)
        return
    m.set_mode(m.mode_mapping()["GUIDED"])
    # soon after boot takeoff is refused until the EKF has a position, and the copter auto-disarms
    # on the ground, so re-arm and retry until the takeoff is accepted
    end = time.time() + 120
    while True:
        if getattr(m, "log_client", None):
            m.log_client.start()  # arming fails with "Logging failed" while no log client is connected
        res = command(m, mavutil.mavlink.MAV_CMD_COMPONENT_ARM_DISARM, 1, 21196)
        if res == mavutil.mavlink.MAV_RESULT_ACCEPTED and \
                command(m, mavutil.mavlink.MAV_CMD_NAV_TAKEOFF, 0, 0, 0, 0, 0, 0, alt) == \
                mavutil.mavlink.MAV_RESULT_ACCEPTED:
            break
        if time.time() > end:
            raise SystemExit(f"takeoff not accepted within 120 s (last arm result {res})")
        time.sleep(3)
    end = time.time() + 90
    while time.time() < end:
        msg = m.recv_match(type="GLOBAL_POSITION_INT", blocking=True, timeout=1)
        if msg is not None and msg.relative_alt > alt * 900:
            time.sleep(3)  # GUIDED ignores position targets until its takeoff sub-mode ends
            return
    raise SystemExit("takeoff did not reach altitude")


def square(m, side):
    """Yield callables that send the next corner of a square."""
    corners = [(side, 0), (side, side), (0, side), (0, 0)]
    i = 0
    while True:
        north, east = corners[i % 4]
        i += 1
        yield lambda n=north, e=east: target(m, n, e)


def fetch_tasks(m, path, sysfile="@SYS/tasks.txt"):
    ftp = MAVFTP(m, m.target_system, m.target_component)
    ret = ftp.cmd_get([sysfile, path])
    ret = ftp.process_ftp_reply(ret.operation_name, timeout=20)
    if ret.error_code != 0:
        return None
    with open(path) as f:
        return f.read()


def run(port, idle, stress, fly, out=None, tasks_prefix=None, do_reset=True):
    m, hb = connect(port, do_reset)
    streams(m, 2)
    log = LogClient(m)
    log.start()
    no_throttle_failsafe(m)
    set_param(m, "SCHED_DEBUG", 2)
    # per-task stats need SCHED_OPTIONS bit 0, and the first tasks.txt read only switches collection on
    set_param(m, "SCHED_OPTIONS", 1)
    prefix = tasks_prefix or (os.path.splitext(out)[0] if out else "tasks")
    fetch_tasks(m, f"{prefix}-tasks-start.txt")
    end = time.time() + 11  # skip the first PERF report, which covers boot and the param changes
    while time.time() < end:
        m.recv_match(blocking=True, timeout=0.5)
    summary = {"autopilot": hb.autopilot, "vehicle_type": hb.type, "loop_rate": get_param(m, "SCHED_LOOP_RATE")}
    for name in ("AHRS_EKF_TYPE", "SIM_IMU_COUNT", "LOG_BACKEND_TYPE"):
        try:
            summary[name] = get_param(m, name)
        except RuntimeError:
            summary[name] = None  # not in this build
    phases = [("idle", idle, {}), ("stress", stress, {"stress_param": STRESS_PARAM})]
    for name, seconds, kw in phases:
        if seconds > 0:
            summary[name] = collect(m, seconds, **kw)
            # tasks.txt covers the time since the previous read, so read it at the end of every phase
            summary[name]["tasks"] = f"{prefix}-tasks-{name}.txt" if fetch_tasks(m, f"{prefix}-tasks-{name}.txt") else None
    if fly > 0:
        start_flight(m)
        summary["fly"] = collect(m, fly, waypoints=None if is_plane(m) else square(m, 50))
        summary["fly"]["tasks"] = f"{prefix}-tasks-fly.txt" if fetch_tasks(m, f"{prefix}-tasks-fly.txt") else None
        # ESP32 HAL: free / lowest-since-boot / largest block per memory type
        mem = fetch_tasks(m, f"{prefix}-memory.txt", "@SYS/memory.txt")
        for line in (mem or "").splitlines():
            if line.startswith("internal"):
                free, min_free, largest = (int(v) for v in line.split()[1:4])
                summary["internal_ram"] = {"free": free, "min_free": min_free, "largest": largest}
        m.set_mode(m.mode_mapping()["RTL" if is_plane(m) else "LAND"])
    summary["log_blocks_acked"] = log.blocks  # 200-byte blocks; logging runs only while armed (LOG_DISARMED 0)
    log.stop()
    streams(m, 0)
    m.close()
    if out:
        with open(out, "w") as f:
            json.dump(summary, f, indent=1)
    return summary


def cruise(port, hold=0, during=None, do_reset=True):
    """Take off and fly straight at a far target, leaving the copter flying. With hold > 0 stay connected that
    long, acknowledging log blocks so logging load continues, and run during() (e.g. a JTAG measurement)
    meanwhile; then stop streams and disconnect."""
    m, _ = connect(port, do_reset)
    streams(m, 2)
    LogClient(m)  # needed to arm; once disconnected the logger times out and stops sending, as with a lost GCS
    no_throttle_failsafe(m)
    start_flight(m)
    if not is_plane(m):  # a plane just loiters
        for _ in range(15):  # the first target is sometimes ignored, so repeat until moving
            target(m, CRUISE_TARGET_M, 0)
            msg = m.recv_match(type="VFR_HUD", blocking=True, timeout=3)
            if msg is not None and msg.groundspeed > 7:
                break
            time.sleep(2)
        else:
            raise SystemExit("cruise did not start")
    result = {}
    if hold > 0:
        streams(m, 0)  # the log blocks keep flowing; telemetry streams are not needed
        worker = None
        if during is not None:
            worker = threading.Thread(target=lambda: result.update(value=during()))
            worker.start()
        end = time.time() + hold
        while time.time() < end or (worker is not None and worker.is_alive()):
            m.recv_match(blocking=True, timeout=0.5)  # the LogClient hook acknowledges blocks
        if worker is not None:
            worker.join()
    # streams left running into a closed port are harmless, but stop them so the link stays quiet
    streams(m, 0)
    time.sleep(1)
    m.close()
    return result.get("value")


def lockup(port, do_reset=True):
    """Take off, lock up the main loop (the MAVLink crash trigger 42/24/71/93), and report the watchdog
    reboot: time to the first heartbeat and STATUSTEXT, and the watchdog messages (WDG:, restored home)."""
    m, _ = connect(port, do_reset)
    streams(m, 2)
    LogClient(m)
    set_param(m, "FS_THR_ENABLE", 0)
    start_flight(m)
    time.sleep(5)  # persistent data (home, armed, task) is saved at 10 Hz
    m.mav.command_long_send(m.target_system, m.target_component,
                            mavutil.mavlink.MAV_CMD_PREFLIGHT_REBOOT_SHUTDOWN, 0, 42, 24, 71, 93, 0, 0, 0)
    t0 = time.time()
    with contextlib.suppress(Exception):
        while time.time() - t0 < 10:  # until the reset drops the USB port
            m.recv_match(blocking=True, timeout=0.5)
    m.close()
    m = None
    while m is None and time.time() - t0 < 60:
        try:
            m = mavutil.mavlink_connection(port, baud=115200)
        except Exception:
            time.sleep(0.2)
    if m is None:
        raise SystemExit("port did not come back within 60 s")
    first_hb, texts, armed = None, [], None
    end = time.time() + 45
    while time.time() < end:
        msg = m.recv_match(type=["HEARTBEAT", "STATUSTEXT"], blocking=True, timeout=1)
        if msg is None:
            continue
        if msg.get_type() == "HEARTBEAT":
            if first_hb is None:
                first_hb = time.time() - t0
                m.target_system, m.target_component = msg.get_srcSystem(), msg.get_srcComponent()
                streams(m, 2)
            armed = bool(msg.base_mode & mavutil.mavlink.MAV_MODE_FLAG_SAFETY_ARMED)
        else:
            texts.append(f"{time.time() - t0:5.1f} s {msg.text}")
    m.close()
    return {"first_heartbeat_s": first_hb, "armed_after": armed, "statustext": texts}


def perfmon_text():
    buf = io.StringIO()
    with esp32_env.OpenOCD(start=True) as ocd, contextlib.redirect_stdout(buf):
        esp32_jtag.perfmon(ocd, argparse.Namespace(core=0, window=20, mhz=240))
    return buf.getvalue()


def phase_range(summary, phase):
    perf = summary.get(phase, {}).get("perf", [])[1:] or summary.get(phase, {}).get("perf", [])
    if not perf:
        return "-"
    rates = [p["rate_hz"] for p in perf]
    return f"{min(rates)}-{max(rates)} Hz, load {summary[phase]['load_pct_mean']} %"


def apply_params(port, params):
    """Set parameters that need a reboot (e.g. SCHED_LOOP_RATE); the next run() resets the board."""
    m, _ = connect(port)
    for name, value in params.items():
        set_param(m, name, value)
    m.close()


def compare(port, boards, outdir, idle, stress, fly, rates=None, params=None):
    """For each board: flash once, then for each loop rate (or just once) set the parameters, run and perfmon."""
    os.makedirs(outdir, exist_ok=True)
    rows = []
    for board in boards:
        print(f"=== {board}", flush=True)
        subprocess.run([os.path.join(esp32_env.REPO, "Tools/scripts/esp32_idf6_build.sh"), board, "--flash-only",
                        "--port", port], check=True)
        time.sleep(5)
        for rate in rates or [None]:
            label = f"{board}@{rate}Hz" if rate else board
            settings = dict(params or {})
            if rate:
                settings["SCHED_LOOP_RATE"] = rate
            if settings:
                apply_params(port, settings)
            summary = run(port, idle, stress, fly, out=os.path.join(outdir, f"bench-{label}.json"))
            pm = "-"
            if esp32_env.chip(board) == "esp32s3":
                text = cruise(port, hold=10, during=perfmon_text)  # counters read while logging continues
                with open(os.path.join(outdir, f"perfmon-{label}.txt"), "w") as f:
                    f.write(text)
                pm = " | ".join(line.strip() for line in text.splitlines()[:3])
            rows.append((label, phase_range(summary, "idle"), phase_range(summary, "fly"), pm))
            print(f"{label}: idle {rows[-1][1]}; fly {rows[-1][2]}; {pm}", flush=True)
    print("\n| Board | Disarmed | Flight | Core 0 in flight (perfmon) |\n|---|---|---|---|")
    for row in rows:
        print("| " + " | ".join(row) + " |")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", default=esp32_env.default_port(), help="MAVLink serial port (default: $ESP32_PORT)")
    ap.add_argument("--no-reset", action="store_true", help="no esptool reset (non-ESP boards, e.g. an STM32)")
    sub = ap.add_subparsers(dest="cmd", required=True)
    for name in ("run", "compare"):
        p = sub.add_parser(name)
        p.add_argument("--idle", type=float, default=60, help="seconds disarmed")
        p.add_argument("--stress", type=float, default=30, help="seconds of parameter rewrites")
        p.add_argument("--fly", type=float, default=150 if name == "compare" else 0,
                       help="seconds flying a 50 m square at 20 m (0 = skip)")
        if name == "run":
            p.add_argument("--out", help="write the JSON summary here (tasks files go next to it)")
        else:
            p.add_argument("boards", nargs="+")
            p.add_argument("--outdir", default="esp32_compare")
            p.add_argument("--rates", help="comma-separated SCHED_LOOP_RATE values to sweep, e.g. 50,100,200")
            p.add_argument("--set", action="append", default=[], metavar="NAME=VALUE",
                           help="parameter to set before each run (repeatable)")
    c = sub.add_parser("cruise")
    c.add_argument("--hold", type=float, default=0, help="stay connected this long, keeping logging running")
    sub.add_parser("lockup")
    args = ap.parse_args()
    if not args.port:
        ap.error("give --port or set ESP32_PORT")
    if args.cmd == "run":
        print(json.dumps(run(args.port, args.idle, args.stress, args.fly, out=args.out, do_reset=not args.no_reset), indent=1))
    elif args.cmd == "cruise":
        cruise(args.port, hold=args.hold, do_reset=not args.no_reset)
        print("cruising; telemetry streams stopped")
    elif args.cmd == "lockup":
        print(json.dumps(lockup(args.port, do_reset=not args.no_reset), indent=1))
    else:
        rates = [int(r) for r in args.rates.split(",")] if args.rates else None
        params = {k: float(v) for k, v in (s.split("=", 1) for s in args.set)}
        compare(args.port, args.boards, args.outdir, args.idle, args.stress, args.fly, rates, params)


if __name__ == "__main__":
    main()
