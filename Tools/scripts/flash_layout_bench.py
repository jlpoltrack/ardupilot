#!/usr/bin/env python3
'''Fly Copter on simulated sensors through ten modes and record scheduler performance.

Used to compare flash layouts (internal, mixed internal/QSPI, QSPI only) on the WeActH743 boards.
usage: flash_layout_bench.py --label LABEL --port /dev/cu.usbmodemX [--out DIR]
60 s on the ground, takeoff, then each mode with every MAVLink stream at 10 Hz, about 8 minutes in all.
Writes perf.json, tasks.txt, threads.txt and memory.txt.

AP_FLAKE8_CLEAN
'''
import argparse
import json
import math
import os
import re
import signal
import time

from pymavlink import mavutil
from pymavlink.mavftp import MAVFTP

PERF_RE = re.compile(r"PERF: (\d+)/(\d+) \[(\d+):(\d+)\] F=(\d+)Hz sd=(\d+) Ex=(\d+)")
PERF_KEYS = ("long", "loops", "max_us", "min_us", "rate_hz", "sd_us", "extra_us")

# name, mode number, seconds, whether to move the sticks
MODES = (("loiter", 5, 30, True), ("althold", 2, 30, True), ("poshold", 16, 30, True), ("circle", 7, 30, False),
         ("stabilize", 0, 30, True), ("auto", 3, 40, False), ("smart_rtl", 21, 40, False), ("rtl", 6, 50, False))


def log(msg):
    print(f"[{time.strftime('%H:%M:%S')}] {msg}", flush=True)


class Bench:
    def __init__(self, port, outdir):
        self.m = mavutil.mavlink_connection(port, baud=115200, source_system=255)
        self.out = outdir
        self.phase = "boot"
        self.perf = {}
        self.load = {}
        self.logging = {}
        self.skipped = []
        self.sticks = None
        self.last_rc = 0
        self.alt = self.climb = 0

    def handle(self, msg):
        '''record PERF texts, CPU load and logging health under the current phase'''
        t = msg.get_type()
        if t == "STATUSTEXT":
            mt = PERF_RE.search(msg.text)
            if mt:
                self.perf.setdefault(self.phase, []).append(dict(zip(PERF_KEYS, map(int, mt.groups()))))
            elif "PERF" not in msg.text:
                log(f"text: {msg.text}")
        elif t == "SYS_STATUS":
            self.load.setdefault(self.phase, []).append(msg.load / 10.0)
            # logging only counts as enabled while it should be writing, i.e. when armed
            if msg.onboard_control_sensors_enabled & mavutil.mavlink.MAV_SYS_STATUS_LOGGING:
                ok = bool(msg.onboard_control_sensors_health & mavutil.mavlink.MAV_SYS_STATUS_LOGGING)
                self.logging.setdefault(self.phase, []).append(ok)
        elif t == "LOCAL_POSITION_NED":
            self.alt, self.climb = -msg.z, -msg.vz

    def wait_msg(self, mtypes, cond, timeout):
        '''handle messages until one of mtypes meets cond'''
        end = time.time() + timeout
        while time.time() < end:
            if self.sticks is not None and time.time() - self.last_rc > 0.1:
                self.last_rc = time.time()
                self.send_sticks()
            msg = self.m.recv_match(blocking=True, timeout=0.2)
            if msg is None:
                continue
            self.handle(msg)
            if msg.get_type() in mtypes and cond(msg):
                return msg
        return None

    def pump(self, seconds):
        self.wait_msg((), None, seconds)

    def command(self, cmd, *params):
        self.m.mav.command_long_send(self.m.target_system, self.m.target_component, cmd, 0, *params, *[0] * (7 - len(params)))

    def get_home(self):
        '''home is only known once EKF3 has the simulated GPS'''
        for _ in range(60):
            self.command(mavutil.mavlink.MAV_CMD_GET_HOME_POSITION)
            home = self.wait_msg(("HOME_POSITION",), lambda h: True, 3)
            if home:
                return home
        raise RuntimeError("no home position")

    def upload_mission(self, home):
        '''upload a 40 m box at 20 m, flown twice'''
        mav = mavutil.mavlink
        items = [(home.latitude, home.longitude)]
        for n, e in [(40, 0), (40, 40), (0, 40), (0, 0)] * 2:
            scale = math.cos(math.radians(home.latitude * 1e-7))
            items.append((int(home.latitude + n / 111319.5 * 1e7), int(home.longitude + e / (111319.5 * scale) * 1e7)))
        self.m.mav.mission_count_send(self.m.target_system, self.m.target_component, len(items))
        while True:
            r = self.wait_msg(("MISSION_REQUEST", "MISSION_REQUEST_INT", "MISSION_ACK"), lambda r: True, 10)
            if r is None or (r.get_type() == "MISSION_ACK" and r.type != mav.MAV_MISSION_ACCEPTED):
                raise RuntimeError("mission upload failed")
            if r.get_type() == "MISSION_ACK":
                return
            self.m.mav.mission_item_int_send(self.m.target_system, self.m.target_component, r.seq,
                                             mav.MAV_FRAME_GLOBAL_RELATIVE_ALT_INT, mav.MAV_CMD_NAV_WAYPOINT,
                                             0, 1, 0, 0, 0, 0, *items[r.seq], 20)

    def send_sticks(self):
        '''there is no receiver: centre the sticks, or move them around for the piloted modes'''
        roll = pitch = throttle = yaw = 1500
        if self.sticks:
            t = time.time()
            roll += int(150 * math.sin(t))
            pitch += int(150 * math.cos(t))
            yaw += int(100 * math.sin(t / 3))
        if self.phase == "stabilize":
            # no altitude control of its own
            throttle += int(max(-150, min(150, 30 * (20 - self.alt) - 60 * self.climb)))
        self.m.mav.rc_channels_override_send(self.m.target_system, self.m.target_component,
                                             roll, pitch, throttle, yaw, 0, 0, 0, 0)

    def fly_mode(self, name, number, seconds, sticks):
        '''fly one mode, confirmed from the heartbeat; one the vehicle refuses is recorded and skipped'''
        for _ in range(5):
            self.m.set_mode(number)
            if self.wait_msg(("HEARTBEAT",), lambda h: h.autopilot != 8 and h.custom_mode == number, 3):
                break
        else:
            log(f"could not enter {name}")
            self.skipped.append(name)
            return
        self.phase = name
        log(f"phase {name}")
        self.sticks = sticks
        self.pump(seconds)
        self.sticks = False

    def run(self):
        self.m.wait_heartbeat(timeout=30)
        self.m.param_set_send("SCHED_DEBUG", 2)
        self.m.mav.request_data_stream_send(self.m.target_system, self.m.target_component,
                                            mavutil.mavlink.MAV_DATA_STREAM_ALL, 10, 1)
        log("waiting for home")
        self.upload_mission(self.get_home())
        self.pump(10)

        log("phase idle")
        self.phase = "idle"
        self.pump(60)

        log("phase takeoff")
        self.phase = "takeoff"
        self.m.set_mode(4)
        for _ in range(30):
            self.command(mavutil.mavlink.MAV_CMD_COMPONENT_ARM_DISARM, 1, 21196)
            if self.wait_msg(("HEARTBEAT",), lambda h: h.base_mode & mavutil.mavlink.MAV_MODE_FLAG_SAFETY_ARMED, 2):
                break
        else:
            raise RuntimeError("could not arm")
        self.command(mavutil.mavlink.MAV_CMD_NAV_TAKEOFF, 0, 0, 0, 0, 0, 0, 20)
        self.pump(20)

        log("phase guided")
        self.phase = "guided"
        for n, e in ((40, 0), (40, 40), (0, 40)):
            self.m.mav.set_position_target_local_ned_send(0, self.m.target_system, self.m.target_component,
                                                          mavutil.mavlink.MAV_FRAME_LOCAL_NED, 0b110111111000,
                                                          n, e, -20, 0, 0, 0, 0, 0, 0, 0, 0)
            self.pump(40 / 3)
        self.sticks = False
        self.pump(1)
        for mode in MODES:
            self.fly_mode(*mode)
        self.fly_mode("land", 9, 30, False)

        for name in ("tasks.txt", "threads.txt", "memory.txt"):
            ftp = MAVFTP(self.m, self.m.target_system, self.m.target_component)
            ftp.cmd_get([f"@SYS/{name}", os.path.join(self.out, name)])
            ftp.process_ftp_reply("OpenFileRO", timeout=20)

    def save(self):
        # one figure for all steady flight, from guided to rtl
        steady = [p for p in self.perf if p not in ("boot", "idle", "takeoff", "land")]
        for data in (self.perf, self.load, self.logging):
            data["flight"] = [x for p in steady for x in data.get(p, [])]
        summary = {}
        for phase, p in self.perf.items():
            ld = self.load.get(phase)
            if not p or not ld:
                continue
            summary[phase] = {
                "long_loops": sum(x["long"] for x in p),
                "loops": sum(x["loops"] for x in p),
                "max_loop_us": max(x["max_us"] for x in p),
                "mean_rate_hz": round(sum(x["rate_hz"] for x in p) / len(p), 1),
                "mean_sd_us": round(sum(x["sd_us"] for x in p) / len(p), 1),
                "mean_load_pct": round(sum(ld) / len(ld), 1),
                "max_load_pct": max(ld),
                "logging_bad_reports": self.logging.get(phase, []).count(False),
            }
        with open(os.path.join(self.out, "perf.json"), "w") as f:
            json.dump({"skipped_modes": self.skipped, "summary": summary, "perf": self.perf, "load": self.load}, f)
        print(json.dumps(summary, indent=1))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--label", required=True)
    ap.add_argument("--port", required=True)
    ap.add_argument("--out", default="flash-bench-results")
    args = ap.parse_args()
    outdir = os.path.join(args.out, args.label)
    os.makedirs(outdir, exist_ok=True)
    signal.alarm(900)  # hard limit

    b = Bench(args.port, outdir)
    try:
        b.run()
    finally:
        b.save()
    log(f"done: results in {outdir}")


if __name__ == "__main__":
    main()
