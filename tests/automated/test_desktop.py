"""The desktop: sign in, start menu, apps, a real web page in the browser."""
import time

from session import Failure

TASKBAR = 'Search'       # the box next to the start button

# key on the desktop, name, text in its window
APPS = [
    ('1', 'Terminal', 'Type HELP for commands'),
    ('2', 'Files', '(parent folder)'),
    ('3', 'Clock', 'GUI CLOCK'),
    ('4', 'Network', 'GUI NET'),
    ('5', 'Snake', 'GUI SNAKE'),
    ('7', 'Settings', 'Make SDOS yours'),
    ('t', 'Task manager', 'DESKTOP.BIN'),
]


def sign_in(s):
    m = s.machine
    m.type(s.accounts.passwords[s.accounts.first] + '\n')
    m.wait(TASKBAR, seconds=90, unwanted=('Sign-in failed',))
    time.sleep(2)


def point(m, x, y):
    """Mouse to a place: first into the corner, then by the distance from there."""
    m.mouse(-1500, -1500)
    m.mouse(x, y)


def open_start_menu(m):
    point(m, 24, m.picture.shape[0] - 20)
    m.mouse(click=True)
    m.wait('Browser', 'Clock', seconds=20)


def start_menu(s):
    m = s.machine
    open_start_menu(m)
    m.key('esc')
    m.wait_gone('Browser', 20)


def search(s):
    """Typing in the start menu searches; Enter starts the best match."""
    m = s.machine
    open_start_menu(m)
    m.type('snak')
    m.wait('Best match', 'Snake', seconds=20)
    m.key('ret')
    m.wait('GUI SNAKE', seconds=40)
    m.key('esc')
    m.wait_gone('GUI SNAKE', 30)


def app(s, key, text):
    m = s.machine
    m.key(key)
    m.wait(text, seconds=40)
    time.sleep(1)
    m.key('esc')
    m.wait_gone(text, 30)


def terminal_command(s):
    m = s.machine
    m.key('1')
    m.wait('Type HELP for commands', seconds=40)
    m.type('NODE -e "console.log(6*7000)"\n')
    m.wait('42000', seconds=60)
    m.key('esc')
    m.wait_gone('SDOS Terminal', 30)


def recording(s):
    """The shortcut starts a screen recording and ends it; the recorder says what it saved."""
    m = s.machine
    m.key('ctrl', 'shift', 'r')
    time.sleep(6)
    m.key('ctrl', 'shift', 'r')
    m.wait('Saved', seconds=60, unwanted=('Recording failed', 'Not started'))
    m.save('recorder')
    m.key('esc')
    m.wait_gone('Screen recorder', 30)


def paint(s):
    """Draws a dot with the pencil, saves the picture as PNG, replaces the file and opens it again."""
    m = s.machine
    open_start_menu(m)
    m.type('paint')
    m.wait('Best match', seconds=20)
    m.key('ret')
    m.wait('Eraser', seconds=40)
    m.look()
    y, x = next((y, x) for y, x, text in m.places if 'Eraser' in text)
    point(m, x + 300, y)
    m.mouse(click=True)                         # a dot, with the pencil
    m.wait('new picture*', seconds=20)
    m.key('ctrl', 's')
    m.wait('New folder', seconds=20)
    m.wait('drawing-1.png', seconds=20)
    m.save('save-as')
    m.key('ret')
    m.wait('Saved', seconds=30, unwanted=('Not saved',))
    m.save('paint')
    # The same name again: the dialog asks first, and no means no.
    m.look()
    y, x = next((y, x + 8 * text.index('As...')) for y, x, text in m.places if 'As...' in text)
    point(m, x + 16, y + 3)
    m.mouse(click=True)
    m.wait('Save the picture as', seconds=20)
    m.key('ret')
    m.wait('Replace it?', seconds=20)
    m.save('replace')
    m.key('esc')
    m.wait_gone('Replace it?', 20)
    m.key('ret')
    m.wait('Replace it?', seconds=20)
    m.key('ret')
    m.wait_gone('New folder', 20)
    m.wait('Saved', seconds=30, unwanted=('Not saved',))
    m.key('ctrl', 'o')
    m.wait('Open a picture', seconds=20)
    m.wait('drawing-1.png', seconds=20)
    m.save('open')
    m.key('ret')
    m.wait('Opened', seconds=30, unwanted=('Cannot', 'Not enough memory'))
    m.key('esc')
    m.wait_gone('Eraser', 30)


def browser(s):
    m = s.machine
    m.key('b')
    m.wait('No page loaded yet', seconds=40)
    m.type('http://example.com\n')
    m.wait('Example Domain', 'documentation examples', seconds=120)
    m.save('browser')


def close_browser(s):
    m = s.machine
    m.look()
    titles = [(y, x) for y, x, text in m.places if text.startswith('SDOS Browser') or 'Example Domain' in text]
    if not titles:
        raise Failure('The window of the browser is not on the screen.')
    y = min(titles)[0]
    # The X at the right end of the title bar.
    crosses = [x for cy, x, letter in m.reader.find(m.colors()) if abs(cy - y) <= 2 and letter in 'Xx']
    if not crosses:
        raise Failure('The window has no X.')
    point(m, max(crosses) + 3, y + 3)
    m.mouse(click=True)
    m.wait_gone('BROWSER', 30)


def text_mode(s):
    m = s.machine
    m.key('9')
    m.wait_prompt(60)
    m.run('USER INFO', s.accounts.first + ' UID=')


def run(s, r):
    r.section('Desktop')
    r.check('Sign in', sign_in, s, required=True)
    r.check('Start menu with the mouse', start_menu, s)
    r.check('Search in the start menu', search, s)
    for key, name, text in APPS:
        r.check('App: ' + name, app, s, key, text)
    r.check('Command in the terminal window', terminal_command, s)
    r.check('Screen recording', recording, s)
    r.check('Paint: draw and save', paint, s)
    if r.check('Browser opens example.com', browser, s):
        r.check('Close the browser with the mouse', close_browser, s)
    r.check('From the desktop to text mode', text_mode, s)
