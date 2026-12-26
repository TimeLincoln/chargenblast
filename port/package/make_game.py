#!/usr/bin/env python3
"""make_game.py --kit KIT --find PLACE: prints `found PATH` for the first disc image of the right game in PLACE (a file, or a folder and the
folders in it), and `wrong NAME: WHY` for an image that has the game's name, or was given, and is not it.

make_game.py --kit KIT --home HOME --disc DISC [--wide 0|1] [--jobs N]: makes the game on the player's machine from the player's own disc.

The packages (linux/, windows/) hold nothing made from the game: the disc's files and everything built from them are made here.

  KIT   the package's kit folder (read only):  ID  tree/  (the repo's files the build needs)  env.txt  (NAME=value lines, @KIT@ is this folder:
        CC, CXX, OPT, NM, OBJCOPY and PATH additions the build's tools need)  and, for Windows, made/ (runtime.sym, needs.txt), chargenblast.exe, SDL3.dll
  HOME  where the game is made and put: HOME/make (the work, removed at the end), HOME/bin (the game, ready to run), HOME/made-by (KIT/ID)
  DISC  the disc's .gdi, or a folder holding it

Progress goes to stdout as `PERCENT text` lines, a failure as `ERROR text` (the last line, exit code 1); the full log is HOME/make.log.
Stdlib only."""
import argparse, hashlib, os, re, shutil, subprocess, sys, time

SHA1 = '9b7af693759a929e783b69e4de77019bd64e1669'          # of the supported release's boot file (setup.sh checks the same)
BOOT = '1ST_READ.US'
KIT = ''
WINDOWS = os.name == 'nt'
EXE = '.exe' if WINDOWS else ''


def say(percent, text):
    print('%d %s' % (percent, text), flush=True)


def fail(text):
    print('ERROR ' + text, flush=True)
    sys.exit(1)


def cue_to_gdi(cue, folder):
    """the .gdi of a .cue with a file per track (Redump's form: the pause before a track is at the start of its file); as Bangai-O's forge.py"""
    base = os.path.dirname(os.path.abspath(cue))
    tracks, high = [], False
    for line in open(cue, errors='replace'):
        w = line.strip()
        if w.upper().startswith('REM HIGH-DENSITY'):
            high = True
        elif w.upper().startswith('FILE'):
            m = re.match(r'FILE\s+"?(.*?)"?\s+\w+\s*$', w, re.I)
            tracks.append([os.path.join(base, m[1]), high, False, 0])
        elif w.upper().startswith('TRACK') and tracks:
            tracks[-1][2] = 'AUDIO' in w.upper()
        elif w.upper().startswith('INDEX 01') and tracks and tracks[-1][2]:
            m, sec, f = map(int, w.split()[2].split(':'))
            tracks[-1][3] = ((m * 60 + sec) * 75 + f) * 2352
    at, was_high, lines = 0, False, []
    for i, (path, high, audio, pause) in enumerate(tracks):
        if high and not was_high:
            at, was_high = 45000, True
        lines.append('%d %d %d 2352 "%s" %d' % (i + 1, at, 0 if audio else 4, path, pause))
        at += os.path.getsize(path) // 2352
    out = os.path.join(folder, 'disc.gdi')
    with open(out, 'w') as f:
        f.write('%d\n%s\n' % (len(tracks), '\n'.join(lines)))
    return out


def images_in(place):
    """the disc images (.gdi, .cue) of a file or folder, and of the folders in it"""
    if not os.path.isdir(place):
        return [place]
    found = []
    for where in [place] + sorted(e.path for e in os.scandir(place) if e.is_dir() and not e.name.startswith('.')):
        try:
            found += [os.path.join(where, n) for n in os.listdir(where) if n.lower().endswith(('.gdi', '.cue'))]
        except OSError:
            continue
    return found


def as_gdi(image, folder):
    """the image as a .gdi the kit's reader takes; stops with what is wrong with it"""
    kind = os.path.splitext(image)[1].lower()
    if kind == '.cue':
        return cue_to_gdi(image, folder)
    if kind != '.gdi':
        raise ValueError('Pick the disc\'s .gdi or .cue file (a GD-ROM dump with its track files beside it).')
    return image


def boot_file(image, kit, folder):
    """the disc's boot file read from the image; raises ValueError with what is wrong"""
    sys.path.insert(0, os.path.join(kit, 'tree', 'tools', '1-2-baseline'))
    from gdi_read import Disc
    try:
        disc = Disc(as_gdi(image, folder))
        at = [f for f in disc.files() if f[2].lstrip('/').split(';')[0].upper() == BOOT]
        data = disc.read(at[0][0], at[0][1]) if at else b''
    except ValueError:
        raise
    except Exception:
        raise ValueError('Not a whole Dreamcast disc image.')
    if hashlib.sha1(data).hexdigest() != SHA1:
        raise ValueError('Not Charge \'N Blast (USA), or a changed copy.')
    return data


def find(place, kit):
    """prints `found PATH` for the first image of the right game, `wrong NAME: WHY` for one that has its name or was given and is not it"""
    import tempfile
    named = lambda p: p == place or 'charge' in os.path.relpath(p, place).lower() or 'blast' in os.path.relpath(p, place).lower()
    for image in sorted(images_in(place), key=lambda p: (not named(p), p)):
        try:
            with tempfile.TemporaryDirectory() as t:
                boot_file(image, kit, t)
        except ValueError as e:
            if named(image):
                print('wrong %s: %s' % (os.path.basename(image), e), flush=True)
            continue
        print('found ' + image, flush=True)
        return


def find_gdi(disc, folder):
    """the .gdi to read: the image given, or the first of the right game in the folder; a .cue is made into a .gdi in folder"""
    if os.path.isdir(disc):
        for image in sorted(images_in(disc)):
            try:
                boot_file(image, KIT, folder)
            except ValueError:
                continue
            return as_gdi(image, folder)
        fail('There is no disc image of Charge \'N Blast in %s.' % disc)
    try:
        return as_gdi(disc, folder)
    except ValueError as e:
        fail(str(e))


def environment(kit):
    env = dict(os.environ)
    path = []
    for line in open(os.path.join(kit, 'env.txt')):
        line = line.strip().replace('@KIT@', kit)
        if not line or line.startswith('#') or '=' not in line:
            continue
        name, value = line.split('=', 1)
        if name == 'PATH':
            path = [p for p in value.split(os.pathsep) if p]
        else:
            env[name] = value
    if path:
        env['PATH'] = os.pathsep.join(path + [env.get('PATH', '')])
    env['PYTHONDONTWRITEBYTECODE'] = '1'
    return env


def run(args, env, cwd, log, what):
    """runs a program, its output to the log; the first failure ends the whole"""
    log.write('$ %s\n' % ' '.join(args)); log.flush()
    r = subprocess.run(args, cwd=cwd, env=env, stdout=log, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL)
    if r.returncode:
        fail('%s failed (code %d). The log is %s' % (what, r.returncode, log.name))


def run_progress(args, env, cwd, log, what, first, last, pattern, said=None):
    """as run(), with the percent between first and last from the lines pattern matches (group 1 of group 2 done)"""
    log.write('$ %s\n' % ' '.join(args)); log.flush()
    p = subprocess.Popen(args, cwd=cwd, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL, text=True, errors='replace')
    seen = ''
    for line in p.stdout:
        log.write(line); log.flush()
        m = re.search(pattern, line)
        if m:
            say(first + (last - first) * int(m.group(1)) // max(1, int(m.group(2))), what)
        elif said and line.startswith(tuple(said)):
            k = [k for k in said if line.startswith(k)][0]
            say(*said[k])
        elif line.startswith(('link:', 'census:', 'block:')):
            say(last, what)
    if p.wait():
        fail('%s failed (code %d). The log is %s' % (what, p.returncode, log.name))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--kit', required=True)
    ap.add_argument('--find')
    ap.add_argument('--home')
    ap.add_argument('--disc')
    ap.add_argument('--wide', default='0')
    # compiles at a time: the machine's cores less one, at most eight (each compile holds a few hundred MB); CHARGENBLAST_JOBS sets it
    ap.add_argument('--jobs', type=int, default=int(os.environ.get('CHARGENBLAST_JOBS') or max(1, min(8, (os.cpu_count() or 2) - 1))))
    a = ap.parse_args()
    global KIT
    KIT = kit = os.path.abspath(a.kit)
    if a.find:
        return find(os.path.abspath(a.find), kit)
    if not a.home or not a.disc:
        ap.error('--home and --disc are needed to make the game')
    home = os.path.abspath(a.home)
    work, out = os.path.join(home, 'make'), os.path.join(home, 'bin')
    os.makedirs(home, exist_ok=True)
    if os.path.exists(work):
        shutil.rmtree(work)
    shutil.copytree(os.path.join(kit, 'tree'), work)             # the build writes into its tree: the kit stays as it was
    py = sys.executable
    env = environment(kit)
    log = open(os.path.join(home, 'make.log'), 'w')

    say(1, 'Reading the disc.')
    gdi = find_gdi(a.disc, work)
    boot = os.path.join(work, '1ST_READ.BIN')
    run([py, '-I', os.path.join(work, 'tools', '1-2-baseline', 'gdi_read.py'), gdi, BOOT, boot], env, work, log, 'Reading the disc')
    if not os.path.exists(boot) or hashlib.sha1(open(boot, 'rb').read()).hexdigest() != SHA1:
        fail('This is not Charge \'N Blast (USA): its boot file is not the one this port was made for.')
    say(4, 'Copying the disc\'s files.')
    data = os.path.join(work, 'build', 'native', 'data')
    run([py, '-I', os.path.join(work, 'tools', 'A-port', 'extract_disc.py'), gdi, data], env, work, log, 'Copying the disc\'s files')
    # the program is named after the disc image in .env (a name without a folder is enough)
    open(os.path.join(work, '.env'), 'w').write('GDI="chargenblast.gdi"\nPORT_WIDESCREEN=%s\n' % ('1' if a.wide == '1' else '0'))

    say(8, 'Splitting the executable into its functions.')
    run([py, '-I', os.path.join(work, 'tools', '1-2-baseline', 'split_asm.py'), boot, open(os.path.join(work, 'BASE')).read().strip(),
         os.path.join(work, 'functions.txt'), work], env, work, log, 'Splitting the executable')
    say(14, 'Writing the game\'s C from its code.')
    env['RECIPE_JOBS'] = str(a.jobs)
    run_progress([py, '-I', os.path.join(work, 'port', 'package', 'c_recipe.py'), 'write', work], env, work, log, 'Writing the game\'s C', 14, 30,
                 r'step (\d+) (\d+)')
    shutil.rmtree(os.path.join(work, 'asm'), ignore_errors=True)
    say(30, 'Making the game\'s code.')
    if WINDOWS or os.path.isdir(os.path.join(kit, 'win')):
        run_progress([py, '-I', os.path.join(work, 'port', 'windows', 'block.py'), '--jobs', str(a.jobs), '--runtime', os.path.join(kit, 'made')],
                     env, work, log, 'Making the game\'s code', 30, 95, r'step (\d+) (\d+)')
    else:
        run_progress([py, '-I', os.path.join(work, 'tools', 'A-port', 'native_build.py'), '--jobs', str(a.jobs)],
                     env, work, log, 'Making the game\'s code', 30, 90, r'compile: (\d+) of (\d+) files done', said={'duplicates:': (90, 'Translating the game\'s code. This takes a few minutes.')})

    say(96, 'Putting the game together.')
    if os.path.exists(out):
        shutil.rmtree(out)
    os.makedirs(out)
    if WINDOWS:
        shutil.copy(os.path.join(work, 'build', 'native-windows', 'disc'), os.path.join(out, 'chargenblast.block'))
        for f in ('chargenblast.exe', 'SDL3.dll'):
            shutil.copy(os.path.join(kit, 'win', f), out)
    else:
        shutil.move(os.path.join(work, 'build', 'native', 'chargenblast'), os.path.join(out, 'chargenblast'))
    shutil.move(data, os.path.join(out, 'data'))
    for f in os.listdir(os.path.join(work, 'port', 'art')):          # the controller picture and the licence beside it
        pass
    shutil.rmtree(work)
    shutil.copy(os.path.join(kit, 'ID'), os.path.join(home, 'made-by'))
    say(100, 'Done.')


if __name__ == '__main__':
    main()
