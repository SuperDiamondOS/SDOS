# USB serial with the pyserial-compatible "serial" module. (Do not name a
# script SERIAL.PY: the script folder is searched first and would hide it.)
# Plug a USB serial adapter (FTDI, CP210x, CH340, PL2303 or an Arduino-style
# CDC-ACM board) into an xHCI port, then: PYTHON /SDOS/EXAMPLES/PYTHON/USBSER.PY
import sys
import serial
from serial.tools import list_ports

ports = list_ports.comports()
if len(ports) == 0:
    print("No USB serial adapters found. USBMNGR lists all USB ports.")
    sys.exit(1)
for port in ports:
    print(port.device, "-", port.description, port.hwid)

ser = serial.Serial(ports[0].device, 115200, timeout=1)
print("Opened", ser)
ser.write(b"hello from SDOS\r\n")
reply = ser.readline()
if len(reply):
    print("Reply:", reply.decode())
else:
    print("No reply within 1 second.")
ser.close()
