"""Files on the data partition: content of many sizes, folders, links, a restart, a power cut."""
import time

from session import Failure
from settings import ARCH


def data(s, mode, folder='~/data'):
    wanted = {'write': 'DATA WRITTEN', 'change': 'DATA WRITTEN', 'check': 'DATA GOOD', 'check-changed': 'DATA GOOD'}[mode]
    s.command('NODE /home/automated/DATA.JS %s %s' % (mode, folder.replace('~', '/home/automated')), wanted, seconds=300)


def get_script(s):
    if 'DATA.JS' not in s.command('DIR ~'):
        s.command('CURL -o /home/automated/DATA.JS %s/DATA.JS' % s.address, seconds=60)
        s.command('DIR ~', 'DATA.JS')


def random_file(s):
    s.command('DD if=/dev/urandom of=/home/automated/random.bin bs=4096 count=512', 'copied 512 blocks', seconds=180)
    s.command('DD if=/dev/zero of=/home/automated/zero.bin bs=4096 count=512', 'copied 512 blocks', seconds=180)
    s.command('DIR ~', '2097152')


def folders(s):
    s.command('NODE -e "require(\'fs\').mkdirSync(\'/home/automated/a/b/c\', {recursive: true})"', seconds=60)
    if ARCH == 'i686':          # no BASH on these images
        s.command('NODE -e "require(\'fs\').writeFileSync(\'/home/automated/a/b/c/x.txt\', \'deep\')"', seconds=60)
    else:
        s.command('BASH -c "cd ~/a/b/c; echo deep > x.txt; read t < x.txt; echo got-$t"', 'got-deep', seconds=120)
    s.command('DIR ~/a/b/c', 'x.txt')


def restart(s):
    """POWER REBOOT; with -no-reboot QEMU ends there, and the next start is the second half."""
    s.command('PWD')
    s.machine.type('POWER REBOOT\n')
    if not s.machine.wait_end(90):
        raise Failure('POWER REBOOT did not restart the machine.')


def wrong_data_password(s):
    s.on(**s.hardware)
    s.machine.wait('SDOS_DATA unlock password', seconds=240)
    s.machine.type('wrong-password\n')
    s.machine.wait('Incorrect password', seconds=120)
    s.machine.wait('SDOS_DATA unlock password', seconds=30)
    s.wait_start('ACCOUNTS')


def start_again(s):
    s.on(**s.hardware)
    s.wait_start('ACCOUNTS')


def second_user(s):
    s.sign_in_text('tester')
    s.machine.run('USER INFO', 'tester UID=')
    s.machine.run('PWD', '/home/tester')
    s.machine.type('EXIT\n')
    s.machine.wait('ACCOUNTS', seconds=90)
    s.sign_in_text('automated')


def power_cut(s):
    """Pulls the plug while files are written. The journal must keep the volume and the older files intact."""
    m = s.terminal()
    m.type('NODE /home/automated/DATA.JS busy /home/automated/busy\n')
    m.wait('BUSY WRITING', seconds=60)
    time.sleep(6)
    s.off()
    s.on(**s.hardware)
    s.wait_start('ACCOUNTS')
    s.sign_in_text('automated')


def after_power_cut(s):
    data(s, 'check-changed')
    data(s, 'write', '~/after')
    data(s, 'check', '~/after')


def run(s, r, journal):
    r.section('Files')
    r.check('Test program is there', get_script, s)
    r.check('Write files of many sizes', data, s, 'write')
    r.check('Read them back', data, s, 'check')
    r.check('Large files', random_file, s)
    r.check('Folders', folders, s)
    r.check('Restart', restart, s)
    if s.encrypted:
        r.check('Wrong data password is refused', wrong_data_password, s, required=True)
    else:
        r.check('Start again', start_again, s, required=True)
    r.check('Second account', second_user, s)
    r.check('Files after the restart', data, s, 'check')
    r.check('Overwrite with other content', data, s, 'change')
    r.check('Read the new content', data, s, 'check-changed')
    if journal:
        r.check('Start after a power cut', power_cut, s)
        r.check('Files after the power cut', after_power_cut, s)
