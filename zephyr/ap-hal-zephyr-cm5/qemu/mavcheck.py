"""Is the ArduPlane in QEMU alive? Connect to its SERIAL0 (QEMU serial on a TCP socket), report heartbeats,
the autopilot/vehicle type, a parameter read, and whatever attitude/status/text messages arrive."""
import sys
import time

from pymavlink import mavutil

url = sys.argv[1]
secs = float(sys.argv[2]) if len(sys.argv) > 2 else 60
m = mavutil.mavlink_connection(url, source_system=255)
t0 = time.time()
seen = {}
hb = 0
asked = False
while time.time() - t0 < secs:
    msg = m.recv_match(blocking=True, timeout=1)
    if msg is None:
        continue
    t = msg.get_type()
    if t == 'BAD_DATA':
        continue
    seen[t] = seen.get(t, 0) + 1
    if t == 'HEARTBEAT' and msg.get_srcSystem() != 255:
        hb += 1
        if hb == 1:
            print(f"{time.time()-t0:6.1f}s first HEARTBEAT: sys {msg.get_srcSystem()} autopilot {msg.autopilot} "
                  f"type {msg.type} mode {msg.custom_mode} status {msg.system_status}", flush=True)
            m.target_system = msg.get_srcSystem()
            m.target_component = msg.get_srcComponent()
        if not asked:
            m.mav.param_request_read_send(m.target_system, m.target_component, b'SYSID_THISMAV', -1)
            m.mav.request_data_stream_send(m.target_system, m.target_component,
                                           mavutil.mavlink.MAV_DATA_STREAM_ALL, 4, 1)
            asked = True
    elif t == 'PARAM_VALUE':
        print(f"{time.time()-t0:6.1f}s PARAM_VALUE {msg.param_id}={msg.param_value} (count {msg.param_count})",
              flush=True)
    elif t == 'STATUSTEXT':
        print(f"{time.time()-t0:6.1f}s STATUSTEXT: {msg.text}", flush=True)
    elif t == 'ATTITUDE' and seen[t] in (1, 20):
        print(f"{time.time()-t0:6.1f}s ATTITUDE roll {msg.roll:.3f} pitch {msg.pitch:.3f} yaw {msg.yaw:.3f}",
              flush=True)
    elif t == 'SYS_STATUS' and seen[t] == 1:
        print(f"{time.time()-t0:6.1f}s SYS_STATUS load {msg.load/10:.1f}% sensors present 0x{msg.onboard_control_sensors_present:x} "
              f"health 0x{msg.onboard_control_sensors_health:x}", flush=True)
print(f"heartbeats {hb} in {secs:.0f}s; message counts: {dict(sorted(seen.items()))}")
