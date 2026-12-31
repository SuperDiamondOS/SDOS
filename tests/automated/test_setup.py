"""The first start: a new data key (encrypted images) and the accounts, typed as a person would."""
import re
import time

from session import Crash, Ended, Failure


def first_start(s):
    s.on()
    s.wait_start('Set data-unlock password' if s.encrypted else 'Make yourself at home')


def short_password_refused(s):
    m = s.machine
    m.type('short\tshort\n')
    m.wait('Use at least 8 characters')


def default_password_refused(s):
    m = s.machine
    m.type('KRNL_DEFAULTPASS\tKRNL_DEFAULTPASS\n')
    m.wait('The built-in default password is not')


def new_data_key(s):
    """Resets the data key (DAK): everything on the partition is encrypted again with a new key."""
    m = s.machine
    m.type(s.accounts.data + '\t' + s.accounts.data + '\n')
    s.data_password = s.accounts.data
    m.wait('Resetting data key', 'Finalizing data key', 'Data-key reset complete', 'Make yourself at home', seconds=180,
           unwanted=('Data reset stopped',))
    # It takes as long as it takes, but it must go on.
    done, moved, told = None, time.time(), time.time()
    while True:
        text = '\n'.join(m.look())
        if 'Make yourself at home' in text:
            return
        if 'Data reset stopped' in text:
            raise Failure('The reset of the data key stopped: ' + text)
        now = re.search(r'(\d+) / (\d+) blocks', text)
        if now and now[1] != done:
            done, moved = now[1], time.time()
        if time.time() - moved > 240:
            raise Failure('The reset of the data key does not go on (%s blocks).' % done)
        if now and time.time() - told > 60:
            s.report.log('    %s of %s blocks' % (now[1], now[2]))
            told = time.time()
        time.sleep(2)


def twice(s, action):
    """A busy computer can pause the machine until the keyboard buffer (16 bytes) is full, and then keys are lost.
    Nothing is saved before the setup is finished, so it can start again once. The log tells about it."""
    try:
        return action(s)
    except (Crash, Ended):
        raise
    except Failure as error:
        s.report.log('    First try: %s' % error)
        s.report.log('    (starting the machine again for a second try)')
    s.on()
    s.wait_start('Make yourself at home')
    return action(s)


def account_page(m):
    if 'Make yourself at home' in '\n'.join(m.look()):
        m.key('ret')
    m.wait('Who will use this computer?')


def wrong_name_refused(s):
    m = s.machine
    account_page(m)
    m.type('root\tabc\tabc\n')
    m.wait('Choose a normal account name')
    # The first field has the focus again: empty all three.
    for _ in range(4):
        m.key('backspace')
    m.key('tab')
    for _ in range(3):
        m.key('backspace')
    m.key('tab')
    for _ in range(3):
        m.key('backspace')
    m.key('up')
    m.key('up')


def accounts(s):
    m, a = s.machine, s.accounts
    word = a.passwords
    account_page(m)
    m.type('%s\t%s\t%s\t' % (a.first, word[a.first], word[a.first]))
    m.key('ret')                # "+ Add account"
    time.sleep(1)
    m.type('%s\t%s\t%s' % (a.second, word[a.second], word[a.second]))
    m.wait(a.first)
    m.wait(a.second)
    m.key('ret')
    m.wait('Secure the root account')
    m.type('%s\t%s\n' % (word['root'], word['root']))
    m.wait('Ready to begin')
    m.wait(a.first)
    m.wait(a.second)
    m.key('ret')
    m.wait('Setup complete', seconds=240)
    m.key('ret')
    m.wait('ACCOUNTS', seconds=60)
    m.wait(a.second)


def wrong_password_refused(s):
    m = s.machine
    m.type('not-the-password\n')
    m.wait('Sign-in failed', seconds=90)


def run(s, r):
    r.section('First start')
    r.check('Start from a USB stick', first_start, s, required=True)
    if s.encrypted:
        r.check('Short data password is refused', short_password_refused, s)
        r.check('Built-in data password is refused', default_password_refused, s)
        r.check('New data key (DAK reset)', new_data_key, s, required=True)
    r.check('Account name "root" is refused', twice, s, wrong_name_refused)
    r.check('Create the accounts automated and tester', twice, s, accounts, required=True)
    r.check('Wrong password is refused', wrong_password_refused, s)
