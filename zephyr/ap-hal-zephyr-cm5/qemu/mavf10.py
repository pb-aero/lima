"""Watch ArduPlane take BB2's own-GPS code as its GPS1, with nothing fed from outside: in the QEMU build gps.c reads a
generated F10 (gps_synth.c: 3D fix, 12 satellites, 12.3 N 45.6 E, 100 m), f10.c makes the fixes and gps_feed.c hands
them to ArduPilot as GPS_INPUT through the HAL's loopback SERIAL2. Passes when GPS_RAW_INT shows that fix and EKF3
reports a position there. Those coordinates exist nowhere else in the image or this script."""
import sys, time
from pymavlink import mavutil
m = mavutil.mavlink_connection(sys.argv[1], source_system=255)
m.wait_heartbeat(timeout=20)
m.mav.request_data_stream_send(m.target_system, m.target_component, mavutil.mavlink.MAV_DATA_STREAM_ALL, 2, 1)
LAT, LON, ALT = 123000000, 456000000, 100.0
secs = float(sys.argv[2]) if len(sys.argv) > 2 else 60
t0 = time.time(); last = None; gps = None; pos = None; first_fix = None; first_pos = None; gps_n = 0; heap = []
while time.time() - t0 < secs:
    msg = m.recv_match(type=['EKF_STATUS_REPORT', 'STATUSTEXT', 'GLOBAL_POSITION_INT', 'GPS_RAW_INT', 'MEMINFO',
                             'GPS_INPUT'], blocking=True, timeout=0.2)
    if not msg: continue
    t = msg.get_type(); el = time.time() - t0
    if t == 'STATUSTEXT': print(f"{el:5.1f}s STATUSTEXT {msg.text}", flush=True)
    elif t == 'EKF_STATUS_REPORT' and msg.flags != last:
        last = msg.flags; print(f"{el:5.1f}s EKF flags {msg.flags} (0x{msg.flags:x})", flush=True)
    elif t == 'GPS_INPUT': gps_n += 1      # routed on from the loopback channel to this one
    elif t == 'MEMINFO': heap.append(msg.freemem32)
    elif t == 'GPS_RAW_INT':
        gps = msg
        if first_fix is None and msg.fix_type >= 3:
            first_fix = el; print(f"{el:5.1f}s GPS_RAW_INT fix {msg.fix_type} sats {msg.satellites_visible} "
                                  f"{msg.lat} {msg.lon} alt {msg.alt / 1000:.1f} m eph {msg.eph}", flush=True)
    elif t == 'GLOBAL_POSITION_INT':
        pos = msg
        if first_pos is None and msg.lat != 0:
            first_pos = el; print(f"{el:5.1f}s GLOBAL_POSITION_INT {msg.lat} {msg.lon} alt {msg.alt / 1000:.1f} m", flush=True)
print(f"GPS_INPUT seen routed to SERIAL0: {gps_n}; heap free first {heap[0] if heap else None} last {heap[-1] if heap else None}")
ok_gps = gps is not None and gps.fix_type >= 3 and gps.lat == LAT and gps.lon == LON and gps.satellites_visible == 12 \
    and abs(gps.alt / 1000 - ALT) < 0.01
ok_pos = pos is not None and abs(pos.lat - LAT) < 100 and abs(pos.lon - LON) < 100
print(f"last GPS_RAW_INT: {gps.fix_type if gps else None} {gps.lat if gps else None} {gps.lon if gps else None}; "
      f"last GLOBAL_POSITION_INT: {pos.lat if pos else None} {pos.lon if pos else None}")
print("PASS" if ok_gps and ok_pos else f"FAIL (gps {ok_gps}, ekf position {ok_pos})")
sys.exit(0 if ok_gps and ok_pos else 1)
