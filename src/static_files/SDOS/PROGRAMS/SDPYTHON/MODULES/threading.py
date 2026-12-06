# Intentionally reports the current single-threaded runtime's capabilities.
import _thread
available = _thread.available

def get_ident():
    return _thread.get_ident()

def start_new_thread(function, args):
    return _thread.start_new_thread(function, args)
