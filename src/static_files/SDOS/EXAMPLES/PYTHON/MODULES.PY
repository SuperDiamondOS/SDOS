import sys
import os
import time
import helper
from helper import greeting as hello
import native
import socket
import threading

assert sys.modules["helper"] is helper
assert native.double_value(helper.value) == 42
print(hello(name="Aleks"))
print("Program:", sys.executable)
print("Search:", sys.path)
print("OS:", os.name)
assert "MODULES.PY" in os.listdir("/SDOS/EXAMPLES/PYTHON")
print("Time:", time.time())
print("Threads available:", threading.available)
data = {"answer": 42, "payload": b"hello", "pair": (1, 2)}
assert data["payload"][::-1] == b"olleh"
assert data["pair"][1:] == (2,)
try:
    print(data["missing"])
except KeyError as error:
    print("Caught:", str(error))
finally:
    print("Finally works")
print("PYTHON MODULE TEST PASS")
