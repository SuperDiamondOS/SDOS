"""Commands of the base system as a normal user, programs and compilers, users and rights."""
from session import Failure
from settings import ARCH

EXAMPLES = '/SDOS/PROGRAMS/SDCUTILS/EXAMPLES'

# name, command, texts in the output, seconds
COMMANDS = [
    ('HELP', 'HELP', ['Terminal built-ins'], 30),
    ('DIR', 'DIR /', ['SDOS/', 'home/', 'folder(s)'], 30),
    ('PWD', 'PWD', ['/home/automated'], 30),
    ('Variables', 'SET PATH', ['/SDOS/TERM/TOOLS'], 30),
    ('Ring 3 self-test', 'R3TEST', ['all checks passed'], 90),
    ('Task switching', 'PREEMPT', ['PREEMPT PASS'], 120),
    ('CPU', 'CPU', [], 60),
    ('Processes', 'TASKCLI ps', ['EZBOOT.BIN', 'TERMINAL.BIN'], 60),
    ('Memory use', 'TASKCLI usage', ['Live processes'], 30),
    ('Kernel report', 'KERNELDBG -o /home/automated/KDBG.TXT', [], 60),
    ('Drivers', 'DRIVER LIST', ['ATA', 'USB'], 30),
    ('Disks', 'DISKCLI VOLUMES', ['SDOS_SYS', 'SDOS_DATA'], 60),
    ('Services', 'SVCMNGR status', [], 60),
    ('Inspect a program', 'ANALYZE /SDOS/TERM/TOOLS/CPU.BIN', [], 60),
]

PROGRAMS = [
    ('Bash', 'BASH -c "echo $((6*7000))"', ['42000'], 120),
    ('Bash script', 'BASH /SDOS/EXAMPLES/BASH/SORT5.SH', [], 120),
    ('SDPython', 'PYTHON /SDOS/EXAMPLES/PYTHON/HELLO.PY', ['PYTHON TEST PASS'], 120),
    ('SDPython modules', 'PYTHON /SDOS/EXAMPLES/PYTHON/MODULES.PY', [], 120),
    ('SDNode', 'NODE -e "console.log(6*7000)"', ['42000'], 120),
    ('SDNode example', 'NODE /SDOS/EXAMPLES/NODE/HELLO.JS', [], 120),
]

COMPILERS = [
    ('SDCC', 'SDCC', 'C/API.C', 'KernelApi from a C app'),
    ('TCC', 'TCC', 'C/API.C', 'KernelApi from a C app'),
    ('SDCASM', 'SDCASM', 'ASM/HELLO.ASM', 'Hello from assembly'),
    ('NASM', 'NASM', 'ASM/HELLO.ASM', 'Hello from assembly'),
]

BAD = ('Traceback', 'Usage:', 'failed to', 'exited with an error')


def command(s, line, wanted, seconds):
    output = s.command(line, *wanted, seconds=seconds)
    for text in BAD:
        if text in output:
            raise Failure('%s: %s' % (line, output.strip()[-300:]))


def compiler(s, tool, source, text):
    result = '/home/automated/%s.BIN' % ('T' + tool[:6])
    output = s.command('%s %s/%s -o %s' % (tool, EXAMPLES, source, result), seconds=180)
    if 'error' in output.lower() or 'Unknown command' in output:
        raise Failure(output.strip()[-400:])
    s.command(result, text, seconds=60)


def app_crash(s):
    """A program with a mistake must be stopped alone, with a report, and the system goes on."""
    s.terminal().run('R3TEST NULL', 'crashed', crash=True, seconds=60)
    s.command('PWD', '/home/automated')


def processors(s):
    """SDOS for x86_64 uses all of them; the other one goes on with the first."""
    wanted = s.machine.processors if ARCH == 'x86_64' else 1
    found = s.number(r'(?s).*Processors:\s+(\d+)', s.command('TASKCLI usage', 'Live processes'))
    if int(found) != wanted:
        raise Failure('SDOS uses %s processors, not %d.' % (found, wanted))
    s.command('R3TEST PARALLEL', 'four at once', seconds=120)


def kernel_protected(s):
    s.terminal().run('R3TEST KWRITE', 'crashed', crash=True, seconds=60)
    s.command('PWD', '/home/automated')


def programs_separate(s):
    output = s.terminal().run('R3TEST PEER', 'memory unchanged', crash=True, seconds=60)
    if 'FAIL' in (output or ''):
        raise Failure('A program can read the memory of another one: ' + output)
    s.command('PWD', '/home/automated')


def other_home(s):
    output = s.command('APPTEST who write /home/tester/x.txt write /SDOS/x.txt write /home/automated/mine.txt', seconds=60)
    lines = output.replace('\n', ' ')
    s.report.log('    ' + lines)
    if s.command('DIR /home/tester', seconds=30).count('x.txt'):
        raise Failure('A user can write into the home folder of another user.')
    s.command('DIR ~', 'mine.txt')


def not_admin(s):
    output = s.command('USER CREATE intruder', seconds=30)
    if 'OK' in output.split() or 'Account starts locked' in output:
        raise Failure('A normal user can create accounts: ' + output)


def root_commands(s):
    s.command('USER CREATE extra', 'Account starts locked')
    s.command('USER RESETPASSWD extra Extra12345', 'OK', seconds=90)
    s.command('USER LIST', 'automated UID=', 'tester UID=', 'extra UID=')
    s.command('USER DELETE extra', 'OK')
    if 'extra UID=' in s.command('USER LIST'):
        raise Failure('The deleted account is still there.')


def rules(s):
    s.command('PERM /home/tester')
    s.command('ENV RELOAD', 'run')


def ssh_server(s):
    m = s.terminal()
    m.type('SSHD START\n')
    # It prints from the background, in the middle of the next command line: wait for that, then get a new line.
    m.wait('listening on port 22', seconds=120)
    m.key('ret')
    s.command('SSHD STATUS', seconds=30)
    s.command('SSHD STOP', seconds=30)


def back_to_user(s):
    s.command('USER LOGIN automated ' + s.accounts.passwords['automated'], 'Switched this terminal', seconds=60)
    s.command('CD')


def run(s, r):
    r.section('Base system')
    for name, line, wanted, seconds in COMMANDS:
        r.check(name, command, s, line, wanted, seconds)
    r.check('A crash stops only the program', app_crash, s)
    r.check('Several processors', processors, s)
    r.check('Programs cannot write kernel memory', kernel_protected, s)
    r.check('Programs cannot read each other', programs_separate, s)
    r.section('Programs')
    for name, line, wanted, seconds in PROGRAMS:
        if ARCH == 'i686' and line.startswith('BASH'):
            continue            # not on these images
        r.check(name, command, s, line, wanted, seconds)
    for name, tool, source, text in COMPILERS:
        if ARCH == 'i686' and name in ('TCC', 'NASM'):
            continue            # not on these images
        if ARCH == 'i686':
            source = source.replace('HELLO.ASM', 'HELLO32.ASM')
        r.check('Compile and run with ' + name, compiler, s, tool, source, text)
    r.section('Users')
    r.check('Home folders are private', other_home, s)
    r.check('Accounts need an administrator', not_admin, s)
    if r.check('Become root', s.become_root):
        r.check('Create and delete an account', root_commands, s)
        r.check('Rules and environment', rules, s)
        r.check('SSH server', ssh_server, s)
        r.check('Back to the normal user', back_to_user, s)
