#!/usr/bin/env python3
"""make_kit.py REPO TOOLS OUT: the repo's files that making the game from a player's disc takes, in OUT (the kit's `tree`).

REPO is the repo's folder, TOOLS its tools folder (dc-decomp-kickoff's, with the repo's edits: git-ignored, so it is a folder of its own).
What is left out: the test cases (tests/), the notes (docs/), the examples and badges, and everything made from a disc (asm/, build/, 1ST_READ.BIN, state/,
sdk-source/), and the decomp's C (src/, sdk/): the kit holds its recipe instead (port/package/recipe.json, c_recipe.py), which has the C
without the functions' bodies and says how the generator writes each from the disc's own code. The disc's files and the C are made on the player's
machine by make_game.py. The kit is checked for game files before it is finished. Stdlib only."""
import os, shutil, sys

TOP = ('functions.txt', 'symbols.txt', 'sdk.txt', 'sdk-verified.txt', 'layout.txt', 'asm-functions.txt', 'BASE', 'KICKOFF', 'status.txt', 'LICENSE')
FOLDERS = ('port',)
RECIPE = ('c_recipe.py', 'recipe.json')          # port/package/: what the maker writes the C with


def copy(src, dst):
    for d, dirs, files in os.walk(src):
        dirs[:] = [x for x in dirs if x not in ('__pycache__', 'package', 'build', '.git')]
        os.makedirs(os.path.join(dst, os.path.relpath(d, src)), exist_ok=True)
        for f in files:
            if f.endswith(('.pyc', '.exe', '.block', '.o')):
                continue
            shutil.copy2(os.path.join(d, f), os.path.join(dst, os.path.relpath(os.path.join(d, f), src)))


def main():
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    repo, tools, out = (os.path.abspath(a) for a in sys.argv[1:])
    if os.path.exists(out):
        sys.exit('%s is there already' % out)
    os.makedirs(out)
    for f in TOP:
        if os.path.exists(os.path.join(repo, f)):
            shutil.copy2(os.path.join(repo, f), out)
    for d in FOLDERS:
        copy(os.path.join(repo, d), os.path.join(out, d))
    copy(tools, os.path.join(out, 'tools'))
    os.makedirs(os.path.join(out, 'port', 'package'), exist_ok=True)
    for f in RECIPE:
        shutil.copy2(os.path.join(repo, 'port', 'package', f), os.path.join(out, 'port', 'package', f))
    # what the player's disc makes must not be in it: the decomp's C, the test cases, the disc's files
    game = [os.path.join(d, f) for d, _, fs in os.walk(out) for f in fs
            if f.lower().endswith(('.bin', '.gdi', '.raw', '.chd')) or (f.startswith('gen_') and f.endswith('.c'))]
    game += [os.path.join(out, d) for d in ('src', 'sdk', 'tests', 'asm') if os.path.exists(os.path.join(out, d))]
    if game:
        shutil.rmtree(out)
        sys.exit('game files in the kit: ' + ' '.join(game))
    n = sum(len(fs) for _, _, fs in os.walk(out))
    print('%d files in %s' % (n, out))


if __name__ == '__main__':
    main()
