"""Run every check, and say plainly what passed.

There are fifty-seven test suites and a syntax checker. Twenty-three commands that each take a
minute is a thing nobody runs, so this is the one command: it builds and runs all
of them, adds up the assertions, and exits non-zero if anything failed.

    python tools/check-all.py           everything
    python tools/check-all.py --fast    only the suites that need no network
    python tools/check-all.py --list    what it would run, and why

The fast set finishes in well under a minute and covers the path rules, the
installer, and how the push tool reads an address. The rest start real servers on
spare ports and need PHP, so they take longer.

Nothing here touches the project's build directory, any real templates folder, or
the push tool's saved settings. Every suite works in a temporary folder of its own.
"""

import os
import re
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TOOLS = os.path.join(ROOT, 'tools')

# name, needs a network and PHP, one line on what it is for
SUITES = [
    ('test-paths',   False, 'path rules, protected files, git digests, the bad-token throttle'),
    ('test-install', False, 'installFile against a real folder, and where anything landed'),
    ('test-target',  False, 'how the push tool reads an address and builds every URL'),
    ('test-layout',  False, 'panel heights kept inside the screen so the window can always fit'),
    ('test-assign',  False, 'who decides which packs a machine takes: the source, or the machine'),
    ('test-autosave',False, 'naming a recovery copy, and reading back the rundown it came from'),
    ('test-preview', False, 'preview audio levels: peaks, unknown-vs-silent, and meter ballistics'),
    ('test-ograf',   False, 'EBU OGraf manifests: what loads, what is refused, and the default data'),
    ('test-layoutpreset', False, 'named layouts: which settings a preset owns, and the round trip'),
    ('test-mediacheck', False, 'missing media: when it is claimed, and when nothing is claimed'),
    ('test-droprules', False, 'whether a rundown accepts a drop, including into a locked one'),
    ('test-settingscache', False, 'settings answered from memory are the settings in the database'),
    ('test-undosnapshot', False, 'an undo step gives back exactly the rundown it took, stored compressed'),
    ('test-templatepreview', False, 'what the Preview hands a CasparCG template, and how the page fits the panel'),
    ('test-liverunsheet', False, 'the live run sheet page: on air, playing, time left'),
    ('test-presenteroutput', False, 'presenter view on a channel: the address and AMCP commands'),
    ('test-findreplace', False, 'find and replace: what matches, and what the text becomes'),
    ('test-ndiinput', False, 'the NDI Input item: what it sends, and the server source list'),
    ('test-layertakes', False, 'embedded transforms: they start with their item and leave with it'),
    ('test-clipwindow', False, 'a clip with Seek and Length: in, out and time left'),
    ('test-loudness', False, 'loudness: R128 against EBU Tech 3341, and the OSC estimate'),
    ('test-watchfolder', False, 'watch folders: what is in the folder, new to the group, or gone'),
    ('test-runsheet', False, 'run sheet start times, offsets or back-timed'),
    ('test-timetriggers', False, 'items that fire at a time of day'),
    ('test-frozen', False, 'when a playing clip counts as frozen'),
    ('test-loglines', False, 'Help > Show Log: entries, levels, search, following a growing log'),
    ('test-rundownversions', False, 'the last ten saves of a rundown, kept beside it'),
    ('test-referencecapture', False, 'From Preview: NDI, server still or nothing, and why'),
    ('test-readiness', False, 'Check Before Going Live: servers, locked channels, summary'),
    ('test-startupguard', False, 'did the last start finish, did the last session close normally'),
    ('test-hotkeyrelease', False, 'playout hotkeys on key release: arm, Esc cancels, fire on let go'),
    ('test-serverconfig', False, 'casparcg.config editing: kept intact, checked as the server reads it'),
    ('test-serverreleases', False, 'CasparCG Server builds offered for download: releases, nightlies, folders'),
    ('test-referenceimage', False, 'reference images on rundown items: which files, how they are stored, and back'),
    ('test-mediainfo', False, 'the Inspector media line: codec, resolution, rate, alpha and audio from the scanner'),
    ('test-rundowntiming', False, 'rundown timing: hard out, over and under across midnight, clip and duration lengths'),
    ('test-inspectorundo', False, 'which keys in an Inspector field may start an undo step'),
    ('test-asrun', False, 'which server commands the as-run log records, and the CSV it writes'),
    ('test-shotbox', False, 'what the Shotbox panel takes, how many, and where a moved row lands'),
    ('test-logretention', False, 'which daily log files the client deletes: only its own, only past 30 days'),
    ('test-serverprocess', False, 'finding, starting and stopping a server by its path, against a real process'),
    ('test-standingfailures', False, 'server refusals kept per server, cleared by that server, and what to ask again'),
    ('test-checkin',  False, 'where a client reports what it holds, including on the GitHub route'),
    ('test-clientrelease', False, 'which build is published, whether it is newer, and which asset belongs here'),
    ('test-updater', False, 'the script that replaces the client, run against a throwaway installation'),
    ('test-bootstrap', False, 'the standalone updater, for a client too old to update itself'),
    ('test-templateroot', False, 'the push tool templates folder, and what an unset one must not do'),
    ('test-placement', False, 'whether a panel is placed, and so whether its work runs at all'),
    ('test-ograflibrary', False, 'finding OGraf graphics in a template folder, and naming them'),
    ('test-streamcommand', False, 'the Live panel stream command, and that its default is unchanged'),
    ('test-panelregistry', False, 'one list of panels, and every consumer answering from it'),
    ('test-meter',    False, 'what a level meter does between readings: peak hold, clip latch'),
    ('test-medialisting', False, 'reading what a server says it has, and ordering it'),
    ('test-templatescan', False, 'what a template selection reads: the size gate and the once-per-file cache'),
    ('test-bugreport', False, 'what a bug report contains and what it must never contain: the redaction rule'),
    ('test-server',  True,  'the HTTP parser, driven over real sockets with real rubbish'),
    ('test-push',    True,  'a whole push, clicked through the buttons, to a real client'),
    ('test-pull',    True,  'the pull route end to end against a real PHP relay'),
    ('test-github',  True,  'the GitHub pull route against a mock of the API'),
]


def run(name):
    """Build and run one suite. Returns (passed, failed, ok, output)."""
    script = os.path.join(TOOLS, name + '.bat')
    if not os.path.exists(script):
        return (0, 0, False, 'no such suite')

    result = subprocess.run(['cmd', '/c', script], cwd=ROOT,
                            capture_output=True, text=True)
    output = result.stdout + result.stderr

    found = re.search(r'(\d+) passed, (\d+) failed', output)
    if not found:
        # A build failure, or PHP missing, or something else that never got as far
        # as counting. The reason is in the output and worth showing.
        return (0, 0, False, output.strip().splitlines()[-1] if output.strip() else 'no output')

    passed = int(found.group(1))
    failed = int(found.group(2))
    return (passed, failed, failed == 0 and result.returncode == 0, output)


def main():
    # Each suite takes the better part of a minute, so a run that printed nothing
    # until the end would look like a hang. Line buffering makes each result appear
    # as it happens.
    try:
        sys.stdout.reconfigure(line_buffering=True)
    except AttributeError:
        pass

    fast = '--fast' in sys.argv

    if '--list' in sys.argv:
        for name, network, what in SUITES:
            print('  %-13s %-9s %s' % (name, '(network)' if network else '', what))
        return 0

    wanted = [s for s in SUITES if not (fast and s[1])]

    print('Syntax')
    # The last commit and anything uncommitted, not the whole branch: this is the
    # check before a build, and type-checking fifty unchanged files to find nothing
    # is how a check stops being run.
    checker = subprocess.run([sys.executable, os.path.join(TOOLS, 'syntax-check.py')],
                             cwd=ROOT, capture_output=True, text=True)
    syntax_ok = checker.returncode == 0
    for line in checker.stdout.splitlines():
        if 'FAIL' in line or 'passed,' in line or 'no definition' in line or '::' in line:
            print('  ' + line.strip())
    if not checker.stdout.strip():
        print('  nothing changed to check')

    # Compiling a file directly says nothing about whether the real build knows it
    # exists, and a source missing from a CMakeLists fails on the machine none of
    # this runs on.
    print()
    print('Build wiring')
    wiring = subprocess.run([sys.executable, os.path.join(TOOLS, 'check-cmake.py')],
                            cwd=ROOT, capture_output=True, text=True)
    wiring_ok = wiring.returncode == 0
    for line in wiring.stdout.splitlines():
        if line.strip() and not line.startswith('Sources') and not line.startswith('Database'):
            print('  ' + line.strip())

    # The registry made one list of the panels, but MainWindow still has to map an
    # id to an actual widget by hand. This is the only check that reaches it.
    print()
    print('Panels')
    panels = subprocess.run([sys.executable, os.path.join(TOOLS, 'check-panels.py')],
                            cwd=ROOT, capture_output=True, text=True)
    panels_ok = panels.returncode == 0
    for line in panels.stdout.splitlines():
        if line.strip():
            print('  ' + line.strip())

    # A tab that does not scroll draws its rows on top of one another once it stops
    # fitting the dialog, rather than clipping or scrolling. It is invisible until
    # somebody adds one row too many, and then the page is unreadable.
    print()
    print('Settings tabs')
    tabs = subprocess.run([sys.executable, os.path.join(TOOLS, 'check-settings-tabs.py')],
                          cwd=ROOT, capture_output=True, text=True)
    tabs_ok = tabs.returncode == 0
    for line in tabs.stdout.splitlines():
        stripped = line.strip()
        if stripped and stripped != 'Settings tabs':
            print('  ' + stripped)

    # A feature nobody is told about is a feature nobody uses.
    print()
    print('Changelog')
    story = subprocess.run([sys.executable, os.path.join(TOOLS, 'check-changelog.py')],
                           cwd=ROOT, capture_output=True, text=True)
    story_ok = story.returncode == 0
    for line in story.stdout.splitlines():
        if 'NEITHER' in line or 'md only' in line or 'html only' in line or 'gap(s)' in line or 'every feature' in line:
            print('  ' + line.strip())

    # Every member starts with a value: build 289's startup crash was one that did not.
    print()
    print('Members')
    members = subprocess.run([sys.executable, os.path.join(TOOLS, 'check-members.py')],
                             cwd=ROOT, capture_output=True, text=True)
    members_ok = members.returncode == 0
    lines = [line for line in members.stdout.splitlines() if line.strip()]
    for line in (lines if not members_ok else lines[-1:]):
        print('  ' + line.strip())

    # No range-for over `QStringList() << ...`: build 288's editor skipped a check at random.
    loops = subprocess.run([sys.executable, os.path.join(TOOLS, 'check-loops.py')],
                           cwd=ROOT, capture_output=True, text=True)
    loops_ok = loops.returncode == 0
    lines = [line for line in loops.stdout.splitlines() if line.strip()]
    for line in (lines if not loops_ok else lines[-1:]):
        print('  ' + line.strip())

    print()
    print('Suites')

    totalPassed = 0
    totalFailed = 0
    broken = []

    for name, network, _ in wanted:
        started = time.time()
        passed, failed, ok, output = run(name)
        took = time.time() - started

        totalPassed += passed
        totalFailed += failed

        if ok and passed == 0:
            # The suite ran, counted nothing, and exited clean: it stood down on
            # purpose and said why on its own line - the updater suites do this
            # while the client is open. Shown as a skip with that reason, not as
            # "0 passed": that read as a pass, and the total quietly dropped by
            # 33 with no line saying so.
            reason = re.search(r'0 passed, 0 failed\s*\((.*?)\)', output)
            print('  %-13s SKIPPED  %s' % (name, reason.group(1) if reason else 'ran and counted nothing'))
        elif ok:
            print('  %-13s %4d passed            %4.0fs' % (name, passed, took))
        elif passed == 0 and failed == 0:
            # Never ran. A missing PHP is a skip, not a failure: the suite is
            # honest about needing it and saying otherwise would be worse.
            skipped = 'PHP' in output or 'not found' in output
            print('  %-13s %s  %s' % (name, 'SKIPPED' if skipped else 'DID NOT RUN', output[:60]))
            if not skipped:
                broken.append(name)
        else:
            print('  %-13s %4d passed, %d FAILED  %4.0fs' % (name, passed, failed, took))
            broken.append(name)
            for line in output.splitlines():
                if line.strip().startswith('FAIL'):
                    print('        ' + line.strip())

    print()
    print('%d assertions passed, %d failed' % (totalPassed, totalFailed))
    if fast:
        print('(--fast: the suites that need a network were not run)')

    if not syntax_ok:
        print('Syntax check failed.')
    if not wiring_ok:
        print('Build wiring has a problem.')
    if not story_ok:
        print('A feature is missing from the changelog.')
    if not members_ok:
        print('A class member starts with no value (tools/check-members.py --fix).')
    if not loops_ok:
        print('A range-for loops over a temporary list (tools/check-loops.py).')
    if not panels_ok:
        print('A panel is registered but not placed, or a consumer stopped reading the registry.')
    if not tabs_ok:
        print('A Settings tab added in code has no scroll area, so it will overlap as it grows.')
    if broken:
        print('Failed: ' + ', '.join(broken))

    return 0 if (syntax_ok and wiring_ok and story_ok and panels_ok and tabs_ok and members_ok and loops_ok
                 and not broken and totalFailed == 0) else 1


if __name__ == '__main__':
    sys.exit(main())
