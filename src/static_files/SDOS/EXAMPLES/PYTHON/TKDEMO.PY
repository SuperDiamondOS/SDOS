import tkinter as tk


class Demo(tk.Tk):
    def __init__(self):
        super().__init__()
        self.title("SDPython - native Tk widgets")
        self.geometry("380x260")
        self.clicks = 0
        tk.Label(self, text="Python classes. Real SDOS windows.", fg="navy").pack(pady=8)
        self.name = tk.StringVar(self, value="Aleks")
        self.entry = tk.Entry(self, textvariable=self.name, width=28)
        self.entry.pack(pady=6)
        self.message = tk.Label(self, text="Edit your name, then click Hello.")
        self.message.pack(pady=8)
        self.buttons = tk.Frame(self)
        self.buttons.pack(pady=6)
        tk.Button(self.buttons, text="Hello", command=self.hello, width=12).pack(side=tk.LEFT, padx=5)
        tk.Button(self.buttons, text="Close", command=self.destroy, width=12).pack(side=tk.LEFT, padx=5)
        tk.Label(self, text="Tab: next control | Enter: click\nDrag the title bar to move this window.").pack(pady=8)
        self.entry.focus_set()

    def hello(self):
        self.clicks += 1
        self.message.configure(text="Hello, " + self.name.get() + "! Clicks: " + str(self.clicks))


app = Demo()
app.mainloop()
print("TK DEMO CLOSED. Clicks:", app.clicks)
