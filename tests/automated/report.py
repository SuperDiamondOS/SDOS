"""Results: printed while the tests run, and written to results.json for the comment on GitHub."""
import json
import os
import re
import time
import traceback
from pathlib import Path


class Stop(Exception):
    """The rest of this group cannot be tested."""


class Report:
    def __init__(self, folder, name, title):
        self.folder = Path(folder)
        self.folder.mkdir(parents=True, exist_ok=True)
        self.name, self.title = name, title
        self.checks, self.group = [], ''
        self.started = time.time()
        self.machine = self.watch = None

    def log(self, text=''):
        print(text, flush=True)
        if self.watch:
            self.watch.log(text)

    def section(self, name):
        self.group = name
        self.log('\n=== %s' % name)

    def check(self, name, test, *arguments, required=False, **options):
        """Runs one test. With required=True nothing after it makes sense if it fails."""
        self.log('--- ' + name)
        start, problem, picture = time.time(), None, None
        if self.watch:
            self.watch.check_starts(self.group, name)
        try:
            test(*arguments, **options)
        except Stop:
            raise
        except Exception as error:
            problem = str(error) or type(error).__name__
            if type(error).__module__ in ('builtins', 'json.decoder'):
                self.log(traceback.format_exc())
            if self.machine is not None:
                try:
                    picture = self.machine.save('failed-%02d-%s' % (len(self.checks) + 1, re.sub(r'\W+', '-', name.lower())))
                    self.log('    The screen at that moment (%s):' % picture)
                    self.log('\n'.join('    | ' + line for line in self.machine.text))
                except Exception as other:
                    self.log('    No picture: %s' % other)
        seconds = round(time.time() - start, 1)
        self.checks.append({'group': self.group, 'name': name, 'ok': problem is None, 'seconds': seconds,
                            'problem': problem and problem[:600], 'picture': picture})
        if self.watch:
            self.watch.check_ends(problem is None)
        self.log('%s %s (%.0f s)%s' % ('PASS' if problem is None else 'FAIL', name, seconds,
                                      '' if problem is None else ': ' + problem))
        self.write()
        if problem is not None and required:
            raise Stop(name)
        return problem is None

    def skip(self, why):
        """Tests that could not run count as a failure: they must not look like a success."""
        self.checks.append({'group': self.group, 'name': 'The other tests of this part', 'ok': False, 'seconds': 0,
                            'problem': 'Not run, because "%s" failed.' % why, 'picture': None})
        self.log('NOT RUN: the rest of %s, because "%s" failed' % (self.group, why))
        self.write()

    @property
    def failed(self):
        return [c for c in self.checks if not c['ok']]

    def data(self):
        return {'name': self.name, 'title': self.title, 'seconds': round(time.time() - self.started),
                'passed': len(self.checks) - len(self.failed), 'failed': len(self.failed), 'checks': self.checks}

    def write(self):
        (self.folder / 'results.json').write_text(json.dumps(self.data(), indent=1))

    def finish(self):
        self.write()
        lines = ['### %s: %d passed, %d failed' % (self.title, len(self.checks) - len(self.failed), len(self.failed)), '',
                 '| | Part | Test | Seconds | Problem |', '|---|---|---|---|---|']
        for c in self.checks:
            lines.append('| %s | %s | %s | %s | %s |' % (
                '✅' if c['ok'] else '❌', c['group'], c['name'], c['seconds'],
                (c['problem'] or '').replace('|', '\\|').replace('\n', ' ')))
        summary = os.environ.get('GITHUB_STEP_SUMMARY')
        if summary:
            with open(summary, 'a', encoding='utf-8') as output:
                output.write('\n'.join(lines) + '\n\n')
        self.log('\n' + '=' * 70)
        for c in self.checks:
            self.log('%s  %s / %s%s' % ('PASS' if c['ok'] else 'FAIL', c['group'], c['name'],
                                       '' if c['ok'] else ': ' + c['problem']))
        self.log('%s: %d passed, %d failed, %d minutes' % (
            self.title, len(self.checks) - len(self.failed), len(self.failed), (time.time() - self.started) / 60))
        return not self.failed
