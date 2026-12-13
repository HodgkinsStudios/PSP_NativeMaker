#!/usr/bin/env python3
"""Drive an existing native boot probe with a recorded control transcript.

No guest writes beyond the probe's ordinary controller input. All captures and
logs stay in caller-selected private output. Stop at the first fault or rejected
command; never advance a subsequent input after the guest stops running.
"""
import argparse
import json
from pathlib import Path
import re
import subprocess
import sys

READY = re.compile(r'control_ready guest_us=(\d+) result=(\S+) observations=(\d+)')


def read_commands(path, captures):
    commands = []
    names = set()
    stopped = False
    for number, text in enumerate(path.read_text(encoding='utf-8').splitlines(), 1):
        text = text.strip()
        if not text or text.startswith('#'):
            continue
        if stopped:
            raise ValueError(f'command after quit at line {number}')
        cmd, _, args = text.partition(' ')
        if cmd == 'capture':
            # Use only the recorded basename; never reuse an old absolute path.
            name = Path(args.strip()).name
            if not name or name in ('.', '..') or name in names:
                raise ValueError(f'invalid or duplicate capture at line {number}')
            names.add(name)
            text = f'capture {captures / name}'
        elif cmd == 'quit':
            if args:
                raise ValueError(f'arguments after quit at line {number}')
            stopped = True
            continue
        elif cmd not in ('run', 'input', 'threads', 'services', 'regs', 'peek32', 'profile'):
            raise ValueError(f'unknown command at line {number}: {cmd}')
        if len(text.encode('utf-8')) > 4095 or '\x00' in text:
            raise ValueError(f'invalid control line {number}')
        commands.append(text)
    if len(commands) >= 10000:
        raise ValueError('too many commands')
    return commands


def replay(exe, commands, output):
    output.mkdir(parents=True, exist_ok=False)
    captures = output / 'captures'
    captures.mkdir()
    route = read_commands(commands, captures.resolve())
    report = dict(requested_commands=len(route), delivered_commands=0,
                  acknowledged_commands=0, command_errors=[], last_ready=None,
                  terminal=None, stopped_because=None, returncode=None)
    pending = False
    quitting = False
    with (output/'trace.log').open('x', encoding='utf-8') as trace, \
         (output/'stderr.log').open('x', encoding='utf-8') as err:
        proc = subprocess.Popen(exe, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                stderr=err, encoding='utf-8', text=True, bufsize=1)
        try:
            for line in proc.stdout:
                trace.write(line)
                if line.startswith(('observation ', 'control_ready ', 'control_error ', 'result=')):
                    trace.flush()
                if line.startswith('control_error '):
                    report['command_errors'].append(line.strip())
                if line.startswith('result='):
                    report['terminal'] = line.strip()
                match = READY.fullmatch(line.strip())
                if not match:
                    continue
                guest_us, result, observations = match.groups()
                report['last_ready'] = {'guest_us': int(guest_us), 'result': result,
                                        'observations': int(observations)}
                if pending:
                    if not report['command_errors']:
                        report['acknowledged_commands'] += 1
                    pending = False
                if quitting:
                    raise RuntimeError('unexpected ready after quit')
                if report['command_errors']:
                    report['stopped_because'] = 'control_error'
                elif result != 'budget':
                    report['stopped_because'] = 'guest_' + result
                elif report['delivered_commands'] == len(route):
                    report['stopped_because'] = 'transcript_exhausted'
                if report['stopped_because']:
                    cmd = 'quit'
                    quitting = True
                else:
                    cmd = route[report['delivered_commands']]
                    report['delivered_commands'] += 1
                    pending = True
                proc.stdin.write(cmd + '\n')
                proc.stdin.flush()
            report['returncode'] = proc.wait()
        finally:
            if proc.poll() is None:
                proc.terminate()
                try:
                    proc.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    proc.kill()
                    proc.wait()
    report['full_transcript'] = (report['acknowledged_commands'] == len(route)
                                 and not report['command_errors']
                                 and report['terminal'] is not None)
    (output/'report.json').write_text(json.dumps(report, indent=2)+'\n', encoding='utf-8')
    return report


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--commands', type=Path, required=True)
    p.add_argument('--output', type=Path, required=True)
    p.add_argument('probe', nargs=argparse.REMAINDER)
    a = p.parse_args()
    exe = a.probe[1:] if a.probe[:1] == ['--'] else a.probe
    if not exe or '--control-stdin' not in exe:
        p.error('probe command including --control-stdin required after --')
    try:
        report = replay(exe, a.commands, a.output)
    except (OSError, ValueError, RuntimeError) as exc:
        print(f'Boot replay error: {exc}', file=sys.stderr)
        return 2
    print(json.dumps(report, indent=2))
    return 0 if report['full_transcript'] and report['returncode'] in (0, 3) else 1


if __name__ == '__main__':
    sys.exit(main())
