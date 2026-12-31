#!/usr/bin/env python3
"""Comments the results of the automated tests on a pull request or a commit. See automated-tests-comment.yml.

Everything that comes from the tested code (results.json, names) may be made up by its author: it is only shown,
inside a code block, shortened, and never decides where a comment goes.
"""
import io
import json
import os
import re
import subprocess
import time
import urllib.parse
import zipfile

REPOSITORY = os.environ.get('GITHUB_REPOSITORY', '')
WARNING = ('**IMPORTANT:** The `tests/automated` folder was changed and test results could potentially be altered. '
           "It's recommended to verify the changes before trusting the results.")
WORKFLOW_WARNING = ('**IMPORTANT:** The workflow that starts the automated tests was changed and test results could '
                    "potentially be altered. It's recommended to verify the changes before trusting the results.")
UNKNOWN_WARNING = ('**IMPORTANT:** There are too many changed files to tell whether `tests/automated` was changed. '
                   "It's recommended to verify that before trusting the results.")
MAX_COMMENTS = 12


def api(path, *options, raw=False, data=None):
    """The gh program of GitHub talks to the API; it does not send the token along to the download servers."""
    command = ['gh', 'api', path, *options]
    if data is not None:
        command += ['--method', 'POST', '--input', '-']
    done = subprocess.run(command, input=None if data is None else json.dumps(data).encode(), stdout=subprocess.PIPE,
                          stderr=subprocess.PIPE)
    if done.returncode:
        raise RuntimeError('%s: %s' % (path, done.stderr.decode(errors='replace').strip()))
    return done.stdout if raw else json.loads(done.stdout)


def pages(path, key=None, most=30):
    """All entries of a list that GitHub gives in pages of 100."""
    entries = []
    for page in range(1, most + 1):
        part = api('%s%sper_page=100&page=%d' % (path, '&' if '?' in path else '?', page))
        part = part[key] if key else part
        entries += part
        if len(part) < 100:
            break
    return entries


def find_pull_request(run):
    """The open pull request with exactly the tested commit. Its number is never taken from the tests."""
    owner = run['head_repository']['owner']['login']
    for pull in pages('repos/%s/pulls?state=open' % REPOSITORY):
        head = pull['head']
        if head['sha'] == run['head_sha'] and head['ref'] == run['head_branch'] and head['user']['login'] == owner:
            return pull['number']
    return None


def changed_files(run, pull):
    """(names, complete)"""
    if pull:
        files = pages('repos/%s/pulls/%d/files' % (REPOSITORY, pull))
        complete = len(files) < 3000
    else:
        # Everything since the last run on this branch, not only the newest commit.
        before = [r for r in api('repos/%s/actions/workflows/%d/runs?event=push&branch=%s&per_page=20' % (
            REPOSITORY, run['workflow_id'], urllib.parse.quote(run['head_branch'], safe='')))['workflow_runs'] if r['run_number'] < run['run_number']]
        files = None
        if before:
            try:
                files = api('repos/%s/compare/%s...%s' % (REPOSITORY, before[0]['head_sha'], run['head_sha']))['files']
            except RuntimeError as error:        # the older commit may be gone
                print(error)
        if files is None:
            files = api('repos/%s/commits/%s' % (REPOSITORY, run['head_sha'])).get('files', [])
        complete = len(files) < 300
    names = set()
    for entry in files:
        names.update(filter(None, (entry['filename'], entry.get('previous_filename'))))
    return names, complete


def warnings(names, complete):
    result = []
    if any(n.lower().startswith('tests/automated/') for n in names):
        result.append(WARNING)
    if any(n.lower().startswith('.github/workflows/automated-tests') for n in names):
        result.append(WORKFLOW_WARNING)
    if not complete and not result:
        result.append(UNKNOWN_WARNING)
    return result


def plain(value, length):
    """Text for a code block: one line, no backticks, only printable characters."""
    text = ''.join(c if c.isprintable() else ' ' for c in str(value)).replace('`', "'")
    text = re.sub(' +', ' ', text).strip()
    return text if len(text) <= length else text[:length - 3] + '...'


def read_results(archive):
    """results.json out of the artifact, or None if it is not what the tests write."""
    try:
        with zipfile.ZipFile(io.BytesIO(archive)) as files:
            entry = files.getinfo('results.json')
            if entry.file_size > 1 << 20:
                return None
            results = json.loads(files.read(entry))
        checks = [{'ok': c['ok'] is True, 'name': plain(c['name'], 80), 'group': plain(c['group'], 80),
                   'problem': plain(c['problem'] or '', 300)} for c in results['checks'][:500]]
        return {'title': re.sub(r'[^\w ,.-]', '', plain(results['title'], 60)), 'checks': checks,
                'minutes': max(1, round(float(results['seconds']) / 60))}
    except (KeyError, TypeError, ValueError, AttributeError, OverflowError, zipfile.BadZipFile, RuntimeError):
        return None


def text_of(job, results, sha):
    """The comment for one finished job."""
    good = job['conclusion'] == 'success'
    link = '[log](%s)' % job['html_url']
    if not results or not results['checks']:
        return '### ❌ Automated tests: %s\n\nNo results (the job ended with "%s"). See the %s for more.\n\nCommit %s' % (
            re.sub(r'[^\w -]', '', job['name'])[:60], job['conclusion'], link, sha)
    failed = [c for c in results['checks'] if not c['ok']]
    passed = len(results['checks']) - len(failed)
    # A job that failed although every listed test passed must not look good.
    good = good and not failed
    lines = ['### %s Automated tests: %s' % ('✅' if good else '❌', results['title']), '',
             '**%d passed, %d failed**, %d minutes. See the %s for more.' % (passed, len(failed), results['minutes'], link)]
    if not failed and not good:
        lines += ['', 'The job itself ended with "%s".' % job['conclusion']]
    if failed:
        lines += ['', '```text']
        for c in failed[:40]:
            lines += ['FAIL  %s: %s' % (c['group'], c['name']), '      %s' % c['problem']]
        if len(failed) > 40:
            lines.append('... and %d more' % (len(failed) - 40))
        lines.append('```')
    groups = {}
    for c in results['checks']:
        count = groups.setdefault(c['group'], [0, 0])
        count[0 if c['ok'] else 1] += 1
    lines += ['', '<details><summary>All parts</summary>', '', '```text']
    lines += ['%-4s  %s: %d of %d' % ('FAIL' if bad else 'ok', name, ok, ok + bad) for name, (ok, bad) in list(groups.items())[:60]]
    lines += ['```', '', '</details>', '', 'Commit %s' % sha]
    return '\n'.join(lines)[:60000]


def already_there(comments):
    """The marks of our own comments. Only the very last line counts: the text above may come from the tested code."""
    marks = set()
    for entry in comments:
        mark = re.search(r'\n<!-- automated-tests ([0-9]+ [0-9]+ [a-z0-9-]+) -->\s*\Z', entry.get('body') or '')
        if mark and (entry.get('user') or {}).get('login') == 'github-actions[bot]':
            marks.add(mark[1])
    return marks


def main():
    with open(os.environ['GITHUB_EVENT_PATH'], encoding='utf-8') as source:
        run = json.load(source)['workflow_run']
    sha, attempt = run['head_sha'], run['run_attempt']
    pull = None
    if run['event'] == 'pull_request':
        pull = find_pull_request(run)
        if not pull:
            print('No open pull request has the commit %s: nothing to comment.' % sha)
            return
    target = 'repos/%s/issues/%d/comments' % (REPOSITORY, pull) if pull else 'repos/%s/commits/%s/comments' % (REPOSITORY, sha)
    print('Comments go to ' + target)
    sent = 0
    # GitHub may start this workflow more than once for the same tests: an invisible last line tells what is there.
    there = already_there(pages(target))

    def comment(text, about):
        nonlocal sent
        key = '%d %d %s' % (run['id'], attempt, about)
        if key in there:
            print('Already commented: ' + key)
        elif sent < MAX_COMMENTS:
            api(target, data={'body': '%s\n\n<!-- automated-tests %s -->' % (text, key)})
            there.add(key)
            sent += 1

    for number, warning in enumerate(warnings(*changed_files(run, pull))):
        comment(warning + '\n\nCommit %s' % sha, 'warning-%d' % number)

    done = set()
    while True:
        # First the state of the run, then the jobs: so no job can finish unseen in between.
        state = api('repos/%s/actions/runs/%d/attempts/%d' % (REPOSITORY, run['id'], attempt))['status']
        jobs = pages('repos/%s/actions/runs/%d/attempts/%d/jobs' % (REPOSITORY, run['id'], attempt), 'jobs')
        for job in jobs:
            name = re.fullmatch(r'Build|Test ([a-z0-9-]{1,40})', job['name'])
            if job['id'] in done or job['status'] != 'completed' or not name:
                continue
            done.add(job['id'])
            print('%s: %s' % (job['name'], job['conclusion']))
            # A good build needs no comment of its own, the tests that follow tell more.
            if job['conclusion'] in ('cancelled', 'skipped') or (job['name'] == 'Build' and job['conclusion'] == 'success'):
                continue
            wanted = 'results-%s-%d' % (name[1] or 'build', attempt)
            found = [a for a in api('repos/%s/actions/runs/%d/artifacts?name=%s' % (REPOSITORY, run['id'], wanted))['artifacts']
                     if not a['expired'] and a['size_in_bytes'] < 1 << 20]
            results = read_results(api('repos/%s/actions/artifacts/%d/zip' % (REPOSITORY, found[0]['id']), raw=True)) if found else None
            comment(text_of(job, results, sha), 'job-%d' % job['id'])
        if state == 'completed':
            return
        time.sleep(20)


if __name__ == '__main__':
    main()
