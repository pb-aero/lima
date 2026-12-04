"""Feed ArduPlane a stationary 3D-fix GPS over MAVLink (GPS_INPUT, GPS1_TYPE=14) at 5 Hz, and watch EKF3:
EKF_STATUS_REPORT flags, STATUSTEXT, heap (MEMINFO), attitude and position. Prints heap before/after EKF3 starts."""
import sys, time
from pymavlink import mavutil
m = mavutil.mavlink_connection(sys.argv[1], source_system=255)
m.wait_heartbeat(timeout=20)
m.mav.request_data_stream_send(m.target_system, m.target_component, mavutil.mavlink.MAV_DATA_STREAM_ALL, 2, 1)
LAT, LON, ALT = -35.363261, 149.165230, 584.0      # ArduPilot SITL's default site (CMAC); any point will do
secs = float(sys.argv[2]) if len(sys.argv) > 2 else 60
t0 = time.time(); next_gps = 0; last = None; mem = None; att = None; pos = None; mem0 = None; gps_n = 0
while time.time() - t0 < secs:
    now = time.time()
    if now >= next_gps:
        tow_ms = int((now % 604800) * 1000)
        m.mav.gps_input_send(int(now * 1e6), 0, 0, tow_ms, 2350, 3, int(LAT * 1e7), int(LON * 1e7), ALT,
                             0.8, 1.2, 0.0, 0.0, 0.0, 0.2, 0.5, 0.8, 12)
        gps_n += 1; next_gps = now + 0.2
    msg = m.recv_match(type=['EKF_STATUS_REPORT', 'STATUSTEXT', 'MEMINFO', 'ATTITUDE', 'GLOBAL_POSITION_INT',
                             'GPS_RAW_INT'], blocking=True, timeout=0.05)
    if not msg: continue
    t = msg.get_type(); el = time.time() - t0
    if t == 'STATUSTEXT': print(f"{el:5.1f}s STATUSTEXT {msg.text}", flush=True)
    elif t == 'EKF_STATUS_REPORT' and msg.flags != last:
        last = msg.flags; print(f"{el:5.1f}s EKF flags {msg.flags} (0x{msg.flags:x})  heap free {mem}", flush=True)
    elif t == 'MEMINFO':
        mem = msg.freemem32; mem0 = mem0 or mem
    elif t == 'ATTITUDE': att = msg
    elif t == 'GLOBAL_POSITION_INT': pos = msg
    elif t == 'GPS_RAW_INT' and msg.fix_type >= 3 and gps_n and not getattr(m, '_fixprinted', False):
        m._fixprinted = True; print(f"{el:5.1f}s GPS_RAW_INT fix {msg.fix_type} sats {msg.satellites_visible}", flush=True)
print(f"sent {gps_n} GPS_INPUT; heap free first {mem0} last {mem}")
if att: print(f"attitude roll {att.roll:.4f} pitch {att.pitch:.4f} yaw {att.yaw:.4f} rad")
if pos: print(f"position {pos.lat/1e7:.6f} {pos.lon/1e7:.6f} alt {pos.alt/1000:.1f} m (fed {LAT} {LON} {ALT})")
