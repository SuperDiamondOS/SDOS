# SDOS native Tk-style widgets, without Tcl. See TKINTER.TXT for the subset.
import _tkinter

END = "end"
TOP = "top"
BOTTOM = "bottom"
LEFT = "left"
RIGHT = "right"
X = "x"
Y = "y"
BOTH = "both"
NORMAL = "normal"
DISABLED = "disabled"
_default_root = None


def _master(master):
    if master is None:
        import tkinter
        master = tkinter._default_root
    if master is None:
        raise RuntimeError("Create Tk() before creating widgets")
    return master._handle


def _variable(variable):
    if variable is None:
        return None
    return variable._handle


class Widget:
    def pack(self, side=TOP, fill=None, padx=0, pady=0):
        return self._handle.pack(side=side, fill=fill, padx=padx, pady=pady)

    def place(self, x=0, y=0, width=None, height=None):
        return self._handle.place(x=x, y=y, width=width, height=height)

    def pack_forget(self):
        return self._handle.pack_forget()

    def configure(self, text=None, command=None, bg=None, fg=None, width=None, height=None, textvariable=None, show=None, state=None):
        return self._handle.configure(text=text, command=command, bg=bg, fg=fg, width=width, height=height, textvariable=_variable(textvariable), show=show, state=state)

    config = configure

    def cget(self, key):
        return self._handle.cget(key)

    def __getitem__(self, key):
        return self.cget(key)

    def __setitem__(self, key, value):
        if key == "text":
            self.configure(text=value)
        elif key == "state":
            self.configure(state=value)
        else:
            raise NotImplementedError("Use configure() for other options")

    def destroy(self):
        return self._handle.destroy()

    def focus_set(self):
        return self._handle.focus_set()

    def winfo_exists(self):
        return self._handle.winfo_exists()

    def after(self, ms, func):
        return self._handle.after(ms, func)

    def after_cancel(self, timer):
        return self._handle.after_cancel(timer)

    def update(self):
        return self._handle.update()

    def mainloop(self):
        return self._handle.mainloop()

    def quit(self):
        return self._handle.quit()


class Tk(Widget):
    def __init__(self):
        import tkinter
        self._handle = _tkinter.Tk()
        tkinter._default_root = self

    def title(self, text=None):
        if text is None:
            return self._handle.title()
        return self._handle.title(text)

    def geometry(self, geometry):
        return self._handle.geometry(geometry)

    def protocol(self, name, func):
        return self._handle.protocol(name, func)


class Frame(Widget):
    def __init__(self, master=None, width=0, height=0, bg=None):
        self._handle = _tkinter.Frame(_master(master), width=width, height=height, bg=bg)


class Label(Widget):
    def __init__(self, master=None, text="", textvariable=None, width=0, height=0, bg=None, fg=None):
        self._handle = _tkinter.Label(_master(master), text=text, textvariable=_variable(textvariable), width=width, height=height, bg=bg, fg=fg)


class Button(Widget):
    def __init__(self, master=None, text="", command=None, width=0, height=0, bg=None, fg=None, state=NORMAL):
        self._handle = _tkinter.Button(_master(master), text=text, command=command, width=width, height=height, bg=bg, fg=fg, state=state)

    def invoke(self):
        return self._handle.invoke()


class Entry(Widget):
    def __init__(self, master=None, textvariable=None, width=20, show="", bg=None, fg=None, state=NORMAL):
        self._handle = _tkinter.Entry(_master(master), textvariable=_variable(textvariable), width=width, show=show, bg=bg, fg=fg, state=state)

    def get(self):
        return self._handle.get()

    def insert(self, index, text):
        return self._handle.insert(index, text)

    def delete(self, first, last=None):
        if last is None:
            return self._handle.delete(first)
        return self._handle.delete(first, last)


class StringVar:
    def __init__(self, master=None, value=""):
        self._handle = _tkinter.StringVar(_master(master), value=str(value))

    def get(self):
        return self._handle.get()

    def set(self, value):
        return self._handle.set(str(value))


def mainloop():
    return _master(None).mainloop()
