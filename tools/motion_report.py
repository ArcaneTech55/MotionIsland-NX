#!/usr/bin/env python3
"""Reads the motion recordings of MotionIsland NX and compares motion A (2.4) with motion B.

    python motion_report.py E:/switch/wiisportsresort/motion-log          all recordings of a folder
    python motion_report.py rec-00003.bin --csv out.csv                   one file, and every report as a table

Only Python itself is needed. What it can and cannot say:
 * There is no camera beside you, so nobody knows where your hand really was. Two things are certain without one: gravity in a
   moment without other acceleration (tilt), and what the gyro read (turning). Where the paddle SHOULD point left or right is not
   among them: for that it only has your own presses of "this is forward".
 * "Still" is the word of the console and of a threshold here. Both can be wrong: a hand that aims very slowly looks still.
 * A and B run on the same reports, but the console's drift correction is the one of the motion in use. So each is judged
   only in the time it was in the game."""
import argparse, math, struct, sys
from pathlib import Path

SIZE = {b'S': 42, b'N': 18, b'F': 30, b'G': 27, b'E': 11, b'C': 86}
EVENT = {1: 'forward set with the stick', 2: 'forward set with Down', 3: 'match start', 4: 'motion changed', 5: 'controller attached',
         6: 'calibration from before', 7: 'game closed'}
FILES = 'AB'  # the motion by its number


def blocks(data):
    at = 128
    while at + 12 <= len(data):
        mark, size, dropped = struct.unpack_from('<4sII', data, at)
        if mark != b'BLK1':  # damaged: look for the next one
            at = data.find(b'BLK1', at + 1)
            if at < 0:
                return
            continue
        yield data[at + 12:at + 12 + size], dropped
        at += 12 + size


def records(path):
    """(type, fields) one after the other. A block can end in the middle of a record; the next one goes on with it."""
    data = path.read_bytes()
    if not data.startswith(b'MotionIsland motion 1'):
        raise ValueError(f'{path.name} is no motion recording')
    rest = b''
    for block, dropped in blocks(data):
        rest += block
        at = 0
        while at < len(rest):
            kind = rest[at:at + 1]
            size = SIZE.get(kind)
            if size is None:
                at += 1  # lost the thread, only in a damaged file
                continue
            if at + size > len(rest):
                break
            yield kind, rest[at:at + size]
            at += size
        rest = rest[at:]


def quat(v):
    n = math.sqrt(sum(x * x for x in v))
    return tuple(x / n for x in v) if n > 1000 else None


def mul(a, b):
    return (a[0] * b[0] - a[1] * b[1] - a[2] * b[2] - a[3] * b[3], a[0] * b[1] + a[1] * b[0] + a[2] * b[3] - a[3] * b[2],
            a[0] * b[2] - a[1] * b[3] + a[2] * b[0] + a[3] * b[1], a[0] * b[3] + a[1] * b[2] - a[2] * b[1] + a[3] * b[0])


def conj(q):
    return (q[0], -q[1], -q[2], -q[3])


def angle(a, b):
    e = mul(conj(a), b)
    return 2 * math.degrees(math.atan2(math.sqrt(e[1] ** 2 + e[2] ** 2 + e[3] ** 2), abs(e[0])))


def up(q):  # the room's up, in the hand
    w, x, y, z = q
    return (2 * (x * z - w * y), 2 * (y * z + w * x), 1 - 2 * (x * x + y * y))


def turn(v, dt):  # deg/s for dt seconds
    r = [math.radians(x) * dt for x in v]
    a = math.sqrt(sum(x * x for x in r))
    k = math.sin(a / 2) / a if a > 1e-9 else 0.5
    return (math.cos(a / 2), r[0] * k, r[1] * k, r[2] * k)


def norm(v):
    return math.sqrt(sum(x * x for x in v))


def middle(v, q=0.5):
    if not v:
        return float('nan')
    v = sorted(v)
    return v[int((len(v) - 1) * q)]


class Player:
    def __init__(self):
        self.time = [0.0, 0.0]          # s with A and with B
        self.reports = self.gaps = self.zero = 0
        self.dts = {}
        self.calm = [[], []]            # deg/s the paddle turned that the gyro did not, in calm seconds
        self.calm_gyro = [[], []]       # the gyro's mean in them
        self.tilt = [[], []]            # degrees between "down" of the motion and gravity, in calm moments
        self.shown = [[], []]           # degrees between the measured hand and what the game got, in swings
        self.back = [0, 0]
        self.swings = [0, 0]
        self.events, self.states = [], []
        self.game = {'own': [], 'used': []}
        self.age, self.since, self.work = [], [], []
        self.sums = None
        self.zero_offset = {}
        self.last_shown = None
        self.newest = None
        self.speed = 0.0
        self.given = None

    def report(self, who, dt, gyro, acc, a, b):
        use = who >> 3 & 1
        self.reports += 1
        self.time[use] += dt
        self.gaps += who >> 5 & 1
        self.zero += who >> 4 & 1
        key = round(dt * 1000, 1)
        self.dts[key] = self.dts.get(key, 0) + 1
        q = b if use else a
        self.speed = norm(gyro)
        self.newest = (use, q, gyro)
        if q is None or who & 64:
            self.sums = None
            return
        # Calm seconds: the hand turns less than 8 degrees a second, reports are complete, the same motion all along.
        if self.speed > 8 or dt > 0.0075:
            self.sums = None
            return
        if self.sums is None or self.sums['use'] != use:
            self.sums = {'use': use, 'time': 0.0, 'from': q, 'gyro': (1, 0, 0, 0), 'rate': [0, 0, 0], 'acc': [0, 0, 0]}
            return
        s = self.sums
        s['time'] += dt
        s['gyro'] = mul(s['gyro'], turn(gyro, dt))
        for i in range(3):
            s['rate'][i] += gyro[i] * dt
            s['acc'][i] += -acc[i] * dt
        if s['time'] >= 1:
            self.calm[use].append(angle(s['gyro'], mul(conj(s['from']), q)) / s['time'])
            self.calm_gyro[use].append([x / s['time'] for x in s['rate']])
            f = [x / s['time'] for x in s['acc']]
            zero = self.zero_offset.get(use)
            if zero:
                f = [x - y for x, y in zip(f, zero)]
            n, u = norm(f), up(q)
            if 0.9 < n < 1.1:
                self.tilt[use].append(math.degrees(math.acos(max(-1, min(1, sum(x * y for x, y in zip(f, u)) / n)))))
            self.sums = None

    def frame(self, use, shown, ahead):
        if self.newest and shown and self.speed > 300 and self.newest[1]:
            self.swings[use] += 1
            if self.last_shown:
                step = mul(conj(self.last_shown), shown)
                sign = 1 if step[0] >= 0 else -1
                if sum(sign * step[i + 1] * self.newest[2][i] for i in range(3)) < 0:
                    self.back[use] += 1
            if ahead:
                self.shown[use].append(abs(ahead) * self.speed)
        self.last_shown = shown


def read(files, table=None):
    players = {}
    head = []
    for path in files:
        try:
            head.append((path.name, path.read_bytes()[:128].split(b'\0')[0].decode('ascii', 'replace').split('\n')[1]))
            for kind, r in records(path):
                who = r[1]
                p = players.setdefault(who & 3, Player())
                if kind == b'S':
                    v = struct.unpack_from('<BHH3h3h4h4h4h', r, 1)
                    dt, gyro, acc = v[2] / 10000, [x / 16 for x in v[3:6]], [x / 4096 for x in v[6:9]]
                    system, a, b = quat(v[9:13]), quat(v[13:17]), quat(v[17:21])
                    p.report(who, dt, gyro, acc, a, b)
                    if table:
                        table.write(','.join(map(str, [who & 3, FILES[who >> 3 & 1], v[1], dt, *gyro, *acc, who >> 4 & 1])) + ',' +
                                    ','.join('' if q is None else ' '.join('%.5f' % x for x in q) for q in (system, a, b)) + '\n')
                elif kind == b'F':
                    v = struct.unpack_from('<BIBBHHHh4hhhh', r, 1)
                    p.age.append(v[5] / 10), p.since.append(v[4] / 10), p.work.append(v[6])
                    p.frame(who >> 3 & 1, quat(v[8:12]), v[7] / 10000)
                elif kind == b'G':
                    v = struct.unpack_from('<BB4h4h4h', r, 1)
                    own, given, last = quat(v[2:6]), quat(v[6:10]), quat(v[10:14])
                    if own and given:
                        p.game['own'].append(angle(own, given))
                    if last and p.given:
                        p.game['used'].append(angle(p.given, last))
                    p.given = given
                elif kind == b'E':
                    _, what, ms, value = struct.unpack_from('<BBIf', r, 1)
                    p.events.append((ms / 1000, what, value))
                elif kind == b'C':
                    v = struct.unpack_from('<BIBBH3ff3ff3ff3ffIII', r, 1)
                    s = dict(use=who >> 3 & 1, ms=v[1], console=v[2], rest=v[3], measured=v[4], bias=v[5:8], bias_doubt=v[8], zero_a=v[9:12],
                             doubt_a=v[12], zero_b=v[13:16], doubt_b=v[16], gain=v[17:20], lean=v[20], lost=v[21], dropped=v[22], slow=v[23])
                    p.states.append(s)
                    p.zero_offset = {0: v[9:12], 1: v[13:16]}
        except (ValueError, OSError, struct.error) as e:
            print(f'{path.name}: {e}', file=sys.stderr)
    return head, players


def show(head, players):
    print(f'{len(head)} recordings: {head[0][0]} to {head[-1][0]}, {head[-1][1]}')
    for n, p in sorted(players.items()):
        if not p.reports:
            continue
        print(f'\n=== Player {n + 1}: {sum(p.time) / 60:.1f} min of motion, A {p.time[0] / 60:.1f}, B {p.time[1] / 60:.1f}')
        dts = sorted(p.dts.items(), key=lambda x: -x[1])[:3]
        print(f'Reports: {p.reports}, gaps {p.gaps} ({100 * p.gaps / p.reports:.2f}%), usual spacing', ', '.join(f'{k} ms {100 * v / p.reports:.0f}%' for k, v in dts),
              f'| held at exactly 0 by the console {100 * p.zero / p.reports:.1f}%')
        if p.since:
            print(f'Game: reports taken every {middle(p.since):.1f} ms (1 in 100: {middle(p.since, .99):.1f}), newest one {middle(p.age):.1f} ms old, motion work {middle(p.work):.0f} us (1 in 100: {middle(p.work, .99):.0f})')
        for use in (0, 1):
            if p.time[use] < 5:
                continue
            c, g = p.calm[use], p.calm_gyro[use]
            print(f'-- motion {FILES[use]}')
            if g:
                print('   SENSOR   the gyro in %d calm seconds: middle %s deg/s. Far from 0 on one axis: a rest rate the console leaves.' % (len(g), ' '.join('%+.2f' % middle([x[i] for x in g]) for i in range(3))))
                print(f'   FILTER   the paddle turned by itself, against the gyro: {middle(c):.2f} deg/s, worst tenth {middle(c, .9):.2f}. This is idle sway.')
            if p.tilt[use]:
                print(f'   TILT     off from gravity by {middle(p.tilt[use]):.1f} deg, worst tenth {middle(p.tilt[use], .9):.1f}')
            if p.swings[use]:
                print(f'   SWINGS   {p.swings[use]} pictures in fast swings, the paddle went back in {100 * p.back[use] / p.swings[use]:.1f}%, predicted ahead by {middle(p.shown[use]) if p.shown[use] else 0:.1f} deg')
        if p.game['own']:
            print(f"GAME SIDE   its own estimate was {middle(p.game['own']):.1f} deg from the hand (worst tenth {middle(p.game['own'], .9):.1f}); it is replaced. The sport then used what it was given to {middle(p.game['used']):.1f} deg (worst tenth {middle(p.game['used'], .9):.1f})")
        if p.states:
            s = p.states[-1]
            print('Calibration: console mode %s | A rest rate %s deg/s, measured %d times | accelerometer zero A %s g (sure to %.3f), B %s g (sure to %.3f) | gyro gain %s' % (
                s['console'], ' '.join('%+.2f' % math.degrees(x) for x in s['bias']), s['measured'], ' '.join('%+.3f' % x for x in s['zero_a']), s['doubt_a'],
                ' '.join('%+.3f' % x for x in s['zero_b']), s['doubt_b'], ' '.join('%.3f' % x for x in s['gain'])))
            print(f"Recorder: {s['dropped']} records dropped | reads later than 25 ms: {s['slow']} | reports lost by radio: {s['lost']}")
        last, use = None, None
        lines = {0: [], 1: []}
        for t, what, value in p.events:
            if what == 4:
                use, last = int(value), None
            elif what == 1:
                if last is not None and t > last + 5 and use is not None:
                    lines[use].append(abs(value) / (t - last) * 60)
                last = t
            elif what in (2, 3, 5):
                last = t
        for use in (0, 1):
            if lines[use]:
                print(f'Your own "this is forward" with {FILES[use]}: {len(lines[use])} times, direction had gone {middle(lines[use]):.1f} deg a minute (your hand is never exactly at the same place, so a few degrees mean nothing)')
        if p.events:
            print('Events:', '; '.join(f'{t:.0f}s {EVENT.get(w, w)}' + (f' {FILES[int(v)]}' if w == 4 else f' {v:+.0f} deg' if w == 1 else '') for t, w, v in p.events[-25:]))
    print('\nThis says what the numbers did, not how it felt, and not where your hand was: nothing measured that.')


def main():
    ap = argparse.ArgumentParser(description='Compares motion A and B in recordings of MotionIsland NX.')
    ap.add_argument('path', nargs='+', type=Path, help='recordings, or folders with them')
    ap.add_argument('--csv', type=Path, help='also write every report as a table')
    args = ap.parse_args()
    files = [f for p in args.path for f in (sorted(p.glob('rec-*.bin')) if p.is_dir() else [p])]
    if not files:
        sys.exit('no recordings there')
    table = args.csv.open('w', encoding='ascii') if args.csv else None
    if table:
        table.write('player,motion,number,dt,gyro_x,gyro_y,gyro_z,acc_x,acc_y,acc_z,held_at_zero,console_wxyz,a_wxyz,b_wxyz\n')
    head, players = read(files, table)
    if table:
        table.close()
    if not head:
        sys.exit(1)
    show(head, players)


if __name__ == '__main__':
    main()
