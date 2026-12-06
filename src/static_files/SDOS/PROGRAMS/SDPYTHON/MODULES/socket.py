# First SDOS TCP wrapper. One outgoing connection; not CPython's socket class.
import _socket

def connect(host, port, timeout_ms=3000):
    return _socket.connect(host, port, timeout_ms)

def send(data):
    return _socket.send(data)

def recv(size, timeout_ms=3000):
    return _socket.recv(size, timeout_ms)

def close():
    return _socket.close()

def gethostbyname(host):
    return _socket.gethostbyname(host)
