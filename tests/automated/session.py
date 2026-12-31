"""One image that is started, restarted and signed in to. The test files get this object."""
import functools
import http.server
import re
import threading
import time
from pathlib import Path

import machine
from machine import Crash, Ended, Failure, Machine

FILES = Path(__file__).resolve().parent / 'files'
START = 240         # seconds a start may take on a slow computer without KVM


class Quiet(http.server.SimpleHTTPRequestHandler):
    def log_message(self, *_):
        pass


class Session:
    def __init__(self, image, folder, accounts, report, encrypted):
        self.image, self.folder, self.accounts = image, Path(folder), accounts
        self.report, self.encrypted = report, encrypted
        self.data_password = None           # set by the test that resets the data key
        self.machine = None
        self.starts = 0
        self.hardware = {}
        # SDOS reaches this computer as 10.0.2.2; the server gives it the files in files/ only.
        self.web = http.server.ThreadingHTTPServer(('127.0.0.1', 0), functools.partial(Quiet, directory=str(FILES)))
        threading.Thread(target=self.web.serve_forever, daemon=True).start()
        self.address = 'http://10.0.2.2:%d' % self.web.server_port

    def close(self):
        self.off()
        self.web.shutdown()
        self.web.server_close()

    def off(self):
        if self.machine:
            self.machine.stop()

    def on(self, **hardware):
        """Switches the machine on, with other hardware if wanted."""
        self.off()
        self.starts += 1
        self.hardware = hardware
        self.machine = Machine(self.image, self.folder / ('start-%02d' % self.starts), log=self.report.log, **hardware)
        self.report.machine = self.machine
        self.machine.start()
        return self.machine

    def wait_start(self, *screens):
        """Waits for one of the screens; types the password of an encrypted data partition on the way."""
        # An encrypted partition is read completely when it is unlocked: long on the old USB controllers.
        slow = 4 if self.hardware.get('disk') in ('usb1', 'usb2') else 1
        m, end = self.machine, time.time() + START * slow
        while True:
            seen = m.wait(*screens, 'SDOS_DATA unlock password', seconds=max(5, end - time.time()))
            if seen in screens:
                return seen
            if not self.data_password:
                raise Failure('A new image asks for the password of the data partition.')
            m.type(self.data_password + '\n')
            m.wait_gone('SDOS_DATA unlock password', 90 * slow)

    def sign_in_text(self, user):
        """From the graphical sign-in to a terminal in text mode."""
        m = self.machine
        m.wait('ACCOUNTS', seconds=60)
        time.sleep(1)
        m.key('esc')
        m.wait('Username:', seconds=60)
        m.type(user + '\n')
        m.wait('Password:', seconds=20)
        m.type(self.accounts.passwords[user] + '\n')
        m.wait_prompt(90)

    def terminal(self, user=None):
        """A terminal that answers, whatever the test before has left. Restarts the machine if there is no other way."""
        user = user or self.accounts.first
        m = self.machine
        if m and m.running():
            for keys in ((), ('esc',), ('q',), ('ctrl', 'c')):
                try:
                    if keys:
                        m.key(*keys)
                    m.wait_prompt(4)
                    return m
                except Ended:
                    break
                except Failure:
                    continue
        self.report.log('    (starting the machine again: no terminal answers)')
        self.on(**self.hardware)
        self.wait_start('ACCOUNTS')
        self.sign_in_text(user)
        return self.machine

    def command(self, *arguments, **options):
        return self.terminal().run(*arguments, **options)

    def become_root(self):
        self.command('USER LOGIN root ' + self.accounts.passwords['root'], 'Switched this terminal', seconds=60)
        self.command('USER INFO', 'root UID=1')

    def number(self, pattern, text):
        found = re.search(pattern, text)
        if not found:
            raise Failure('The output does not match %s: %s' % (pattern, text[-300:]))
        return found[1]


__all__ = ['Session', 'Crash', 'Ended', 'Failure', 'machine', 'START']
