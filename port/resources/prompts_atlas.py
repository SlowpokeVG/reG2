#!/usr/bin/env python3
# Builds prompts_colour.png (16 pixel cells in prompts.cpp's order) from greatdocbrown's Gamepad UI (CC0), and the
# Discord key of megacrash's Social Media Icon - Pixel Art (CC0), its 16x16 one, in Discord's blurple; then the Vita's
# buttons, drawn from the PlayStation's:
# prompts_atlas.py <Gamepad UI folder> <gdb-playstation-3.png> <Discord 16x16 png>
import os
import sys
from PIL import Image

# Cells' top left corners in gdb-xbox-2.png: A B X Y, LB RB, View Menu, LT RT; then the sticks' L and R.
XBOX = [(16, 48), (16, 80), (16, 32), (16, 64), (336, 80), (336, 96), (16, 96), (16, 112), (336, 48), (336, 64)]
STICKS = [(216, 32), (280, 32)]
# The d-pad's left arm, from the large block's separate pieces.
DPAD_LEFT = (128, 95)
# In gdb-playstation-3.png: cross circle square triangle, L1 R1, Share Options, L2 R2.
PLAYSTATION = [(16, 192), (16, 176), (16, 208), (16, 160), (128, 112), (128, 128), (16, 240), (16, 256), (128, 80),
               (128, 96)]
# The dark keys (the second set, not pressed) in gdb-keyboard-2.png; Enter and Backspace are two cells wide.
ENTER = (240, 176)
ESCAPE = (32, 128)
DELETE = (432, 256)
LEFT = (304, 208)
RIGHT = (336, 208)
BACKSPACE = (256, 144)
LETTER_ROWS = [(160, 'QWERTYUIOP'), (176, 'ASDFGHJKL'), (192, 'ZXCVBNM')]
# The Discord key's colours, darkest first: its base, shade, face (#5865F2), light edge and logo. Its corners are cut
# round as the keys'.
BLURPLE = [(38, 42, 112), (54, 62, 168), (88, 101, 242), (134, 145, 247), (255, 255, 255)]
CORNERS = [(0, 0), (1, 0), (0, 1), (14, 0), (15, 0), (15, 1), (0, 15), (1, 15), (14, 15), (15, 15)]


# The Vita's L and R from the PlayStation's L1 and R1: the shoulder's face without its text, then the letter on its middle.
VITA_LETTERS = {'L': ['d...', 'd...', 'd...', 'dddd'], 'R': ['ddd.', 'd..d', 'ddd.', 'd..d']}
# Its SELECT and START, two cells wide: a pill in the buttons' colours (a outline, b light top, c face, e shade,
# d letters), the words in 3x5 letters.
PILL = ['.' * 32] * 3 + ['......' + 'a' * 20 + '......',
                         '....aa' + 'b' * 20 + 'aa....',
                         '...abb' + 'c' * 20 + 'bba...',
                         '..ab' + 'c' * 24 + 'ba..'] + ['..a' + 'c' * 26 + 'a..'] * 3 + [
                         '..ae' + 'c' * 24 + 'ea..',
                         '...ae' + 'c' * 22 + 'ea...',
                         '....aa' + 'e' * 20 + 'aa....',
                         '......' + 'a' * 20 + '......'] + ['.' * 32] * 2
FONT = {'S': ['ddd', 'd..', 'ddd', '..d', 'ddd'], 'E': ['ddd', 'd..', 'dd.', 'd..', 'ddd'],
        'L': ['d..', 'd..', 'd..', 'd..', 'ddd'], 'C': ['ddd', 'd..', 'd..', 'd..', 'ddd'],
        'T': ['ddd', '.d.', '.d.', '.d.', '.d.'], 'A': ['.d.', 'd.d', 'ddd', 'd.d', 'd.d'],
        'R': ['dd.', 'd.d', 'dd.', 'd.d', 'd.d']}
# The colours of those letters, from the PlayStation cells.
PALETTE = {'a': (20, 24, 46), 'b': (104, 111, 153), 'c': (64, 73, 115), 'd': (245, 255, 232), 'e': (44, 53, 77)}


def cell(sheet, corner, width=16):
    return sheet.crop((corner[0], corner[1], corner[0] + width, corner[1] + 16))


def plot(picture, rows, left, top):
    for y, row in enumerate(rows):
        for x, c in enumerate(row):
            if c != '.':
                picture.putpixel((left + x, top + y), PALETTE[c] + (255,))


def vita_shoulder(shoulder, letter):
    out = shoulder.copy()
    face = PALETTE['c'] + (255,)
    for y in range(16):
        for x in range(16):
            if out.getpixel((x, y))[:3] == PALETTE['d']:
                out.putpixel((x, y), face)
    plot(out, VITA_LETTERS[letter], 6, 7)
    return out


def vita_pill(word):
    out = Image.new('RGBA', (32, 16))
    plot(out, PILL, 0, 0)
    width = len(word) * 4 - 1
    for i, letter in enumerate(word):
        plot(out, FONT[letter], (32 - width) // 2 + i * 4, 6)
    return out


def vita(playstation):
    """The Vita's cells in the pads' order: the PlayStation's face buttons, L, R, SELECT and START (two cells wide each),
    then the PlayStation's L2 and R2, which it has not."""
    return playstation[:4] + [vita_shoulder(playstation[4], 'L'), vita_shoulder(playstation[5], 'R'), vita_pill('SELECT'),
                              vita_pill('START')] + playstation[8:]


def blurple(icon):
    pixels = [(x, y, icon.getpixel((x, y))) for y in range(16) for x in range(16)]
    colours = sorted({c for _, _, c in pixels if c[3]}, key=lambda c: c[0] * 299 + c[1] * 587 + c[2] * 114)
    out = Image.new('RGBA', (16, 16))
    for x, y, c in pixels:
        if c[3] and (x, y) not in CORNERS:
            out.putpixel((x, y), BLURPLE[colours.index(c)] + (255,))
    return out


def atlas(xbox, playstation, keyboard, discord):
    letters = {}
    for y, keys in LETTER_ROWS:
        for i, k in enumerate(keys):
            letters[k] = (64 + i * 16, y)
    cells = [cell(xbox, c) for c in XBOX]
    ps = [cell(playstation, c) for c in PLAYSTATION]
    cells += ps
    cells += [cell(xbox, c) for c in STICKS]
    cells += [cell(xbox, DPAD_LEFT)]
    cells += [cell(keyboard, ENTER, 32), cell(keyboard, ESCAPE), cell(keyboard, DELETE)]
    cells += [cell(keyboard, LEFT), cell(keyboard, RIGHT), cell(keyboard, BACKSPACE, 32)]
    cells += [cell(keyboard, letters[chr(ord('A') + i)]) for i in range(26)]
    cells += [blurple(discord)]
    cells += vita(ps)
    out = Image.new('RGBA', (sum(c.width for c in cells), 16))
    x = 0
    for c in cells:
        out.paste(c, (x, 0))
        x += c.width
    return out


def load(path):
    return Image.open(path).convert('RGBA')


if __name__ == '__main__':
    gdb = sys.argv[1]
    picture = atlas(load(gdb + '/gdb-xbox-2.png'), load(sys.argv[2]), load(gdb + '/gdb-keyboard-2.png'), load(sys.argv[3]))
    picture.save(os.path.join(os.path.dirname(os.path.abspath(sys.argv[0])), 'prompts_colour.png'), optimize=True)
