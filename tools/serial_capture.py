# Serial capture helper for the yotwo flash moments: reads COM11 for N seconds
# and writes everything to a file. Run from Windows:
#   python C:\Users\schra\serial_capture.py 25 C:\Users\schra\bench.log
import sys
import time

import serial

seconds = float(sys.argv[1]) if len(sys.argv) > 1 else 25.0
out_path = sys.argv[2] if len(sys.argv) > 2 else r"C:\Users\schra\capture.log"

s = serial.Serial("COM11", 115200, timeout=1)
end = time.time() + seconds
with open(out_path, "wb") as f:
    while time.time() < end:
        f.write(s.read(4096))
s.close()
print("captured %d seconds to %s" % (seconds, out_path))
