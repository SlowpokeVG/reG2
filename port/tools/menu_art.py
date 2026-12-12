#!/usr/bin/env python3
"""MAIN MENU's NEW pictures (port/src/frontend_art.cpp) from their sources, sized for the Vita.

    python3 port/tools/menu_art.py <sources> port/resources/menu

<sources> holds the clean pictures the menu was drawn from: 1_Options.png, 1_Play.png, 1_Quit.png, 2_Bonus1.png to
2_Bonus3.png, 2_League.png, 2_Level1.png to 2_Level3.png, 2_Name.png, 2_Restart.png, 3_Tables.png, Credits1.png,
Credits2.png, GameComplete.png, GameCompleteRight.png, PlayerDead.png (the R.I.P. badge), logogta2.png and the DMA
Design and Rockstar logos as SVG. The GTA2 logo is drawn black on white there; it is made white on black, as the
original's: its white and black swapped, its red kept. The menu is a frame 480 lines high, which the Vita shows 544
high: each picture is made the size it takes on the Vita's screen, the photos as JPEG (SDL3 decodes them), the logos
as PNG with their transparency. GAME COMPLETE's 16:9 collage, whose middle has the logo and is under the page's
texts, gives its left side, left of the logo, as a full height photo; the right one is GameCompleteRight.png, cut in
its middle to the left one's width. The SVGs are drawn with librsvg and cairo.
"""
import ctypes
import os
import re
import sys

import numpy
from PIL import Image

VITA = 544 / 480  # the Vita's pixels per pixel of the menu's frame

# Full height photos, from the left edge or the right.
PHOTOS = ['1_Options', '1_Play', '1_Quit', '2_Bonus1', '2_Bonus2', '2_Bonus3', '2_League', '2_Level1', '2_Level2',
          '2_Level3', '2_Name', '2_Restart', '3_Tables', 'Credits1', 'Credits2']

# The GTA2 logo and the R.I.P. badge drawn with their white ring 346 frame pixels wide, as the original's
# (LevelComplete.tga and PlayerDead.tga: the ring from x 147 to 493); the logos in the corners as tall as the
# original's (DMA 49, Rockstar 54).
RING_WIDTH = 346
DMA_HEIGHT = 49
# The red of the logo's 2.
LOGO_RED = (176, 42, 48)
ROCKSTAR_HEIGHT = 54
# GAME COMPLETE's collage (853 x 480): its left side, clear of the logo in its middle, whose ring is from x 197 to 656.
COMPLETE_LEFT = (0, 0, 190, 480)


def save_jpeg(image, path):
    image.convert('RGB').save(path, quality=90, optimize=True, subsampling=0)


def ring_box(image):
    """The white ring's left and right: the widest run of near white pixels."""
    rgb = image.convert('RGB')
    w, h = rgb.size
    px = rgb.load()
    xs = [x for x in range(w) for y in range(0, h, 2) if min(px[x, y]) > 200]
    return min(xs), max(xs) + 1


def swap_black_and_white(image, red):
    """Each pixel taken as a mix of red, white and black, by least squares, and made again with white and black
    swapped: the edges between them stay smooth."""
    pixels = numpy.asarray(image.convert('RGBA'), dtype=numpy.float64)
    rgb = pixels[..., :3] / 255.0
    basis = numpy.array([numpy.array(red) / 255.0, numpy.ones(3)]).T  # columns: red, white (black is 0)
    mix, _, _, _ = numpy.linalg.lstsq(basis, rgb.reshape(-1, 3).T, rcond=None)
    amount_red = numpy.clip(mix[0], 0, 1)
    amount_white = numpy.clip(mix[1], 0, 1 - amount_red)
    amount_black = 1 - amount_red - amount_white
    out = basis @ numpy.array([amount_red, amount_black])
    pixels[..., :3] = numpy.clip(out.T.reshape(rgb.shape) * 255.0 + 0.5, 0, 255)
    return Image.fromarray(pixels.astype(numpy.uint8), 'RGBA')


def scaled(image, width, height):
    return image.resize((max(1, round(width)), max(1, round(height))), Image.LANCZOS)


class RsvgRectangle(ctypes.Structure):
    _fields_ = [('x', ctypes.c_double), ('y', ctypes.c_double), ('width', ctypes.c_double), ('height', ctypes.c_double)]


def svg_to_image(svg_text, width, height):
    """An SVG drawn into a width x height RGBA picture, fitted keeping its shape."""
    rsvg = ctypes.CDLL('librsvg-2.so.2')
    cairo = ctypes.CDLL('libcairo.so.2')
    rsvg.rsvg_handle_new_from_data.restype = ctypes.c_void_p
    rsvg.rsvg_handle_new_from_data.argtypes = [ctypes.c_char_p, ctypes.c_size_t, ctypes.c_void_p]
    rsvg.rsvg_handle_render_document.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.POINTER(RsvgRectangle),
                                                 ctypes.c_void_p]
    cairo.cairo_image_surface_create.restype = ctypes.c_void_p
    cairo.cairo_create.restype = ctypes.c_void_p
    cairo.cairo_create.argtypes = [ctypes.c_void_p]
    cairo.cairo_image_surface_get_data.restype = ctypes.POINTER(ctypes.c_ubyte)
    cairo.cairo_image_surface_get_data.argtypes = [ctypes.c_void_p]
    cairo.cairo_image_surface_get_stride.argtypes = [ctypes.c_void_p]
    cairo.cairo_surface_flush.argtypes = [ctypes.c_void_p]
    cairo.cairo_destroy.argtypes = [ctypes.c_void_p]
    cairo.cairo_surface_destroy.argtypes = [ctypes.c_void_p]

    data = svg_text.encode('utf-8')
    handle = rsvg.rsvg_handle_new_from_data(data, len(data), None)
    if not handle:
        raise RuntimeError('librsvg could not read the SVG')
    surface = cairo.cairo_image_surface_create(0, width, height)  # CAIRO_FORMAT_ARGB32
    cr = cairo.cairo_create(surface)
    viewport = RsvgRectangle(0, 0, width, height)
    if not rsvg.rsvg_handle_render_document(handle, cr, ctypes.byref(viewport), None):
        raise RuntimeError('librsvg could not draw the SVG')
    cairo.cairo_surface_flush(surface)
    stride = cairo.cairo_image_surface_get_stride(surface)
    raw = ctypes.string_at(cairo.cairo_image_surface_get_data(surface), stride * height)
    cairo.cairo_destroy(cr)
    cairo.cairo_surface_destroy(surface)
    # Premultiplied BGRA, row by row, to straight RGBA.
    image = Image.new('RGBA', (width, height))
    out = image.load()
    for y in range(height):
        for x in range(width):
            b, g, r, a = raw[y * stride + x * 4: y * stride + x * 4 + 4]
            if a:
                r, g, b = (min(255, c * 255 // a) for c in (r, g, b))
            out[x, y] = (r, g, b, a)
    return image


def svg_size(svg_text):
    view = re.search(r'viewBox="([^"]+)"', svg_text).group(1).split()
    return float(view[2]), float(view[3])


def main():
    src, dst = sys.argv[1], sys.argv[2]
    os.makedirs(dst, exist_ok=True)
    for name in PHOTOS:
        image = Image.open(os.path.join(src, name + '.png'))
        height = round(480 * VITA)
        save_jpeg(scaled(image, image.width * height / image.height, height), os.path.join(dst, name + '.jpg'))

    # Its few half transparent pixels made whole, on black.
    complete = Image.open(os.path.join(src, 'GameComplete.png')).convert('RGBA')
    flat = Image.new('RGBA', complete.size, (0, 0, 0, 255))
    flat.alpha_composite(complete)
    right = Image.open(os.path.join(src, 'GameCompleteRight.png')).convert('RGB')
    width = round(right.height * COMPLETE_LEFT[2] / COMPLETE_LEFT[3])
    left = (right.width - width) // 2
    for name, side in (('GameCompleteLeft', flat.crop(COMPLETE_LEFT)),
                       ('GameCompleteRight', right.crop((left, 0, left + width, right.height)))):
        height = round(480 * VITA)
        save_jpeg(scaled(side, side.width * height / side.height, height), os.path.join(dst, name + '.jpg'))

    for source, target, mode in (('logogta2.png', 'Logo.png', 'RGBA'), ('PlayerDead.png', 'Rip.png', 'RGB')):
        image = Image.open(os.path.join(src, source)).convert(mode)
        if target == 'Logo.png':
            image = swap_black_and_white(image, LOGO_RED)
        left, right = ring_box(image)
        scale = RING_WIDTH * VITA / (right - left)
        scaled(image, image.width * scale, image.height * scale).save(os.path.join(dst, target), optimize=True)

    with open(os.path.join(src, 'DMA_Design_Logo_(1994-2001).svg'), encoding='utf-8') as f:
        dma = f.read()
    w, h = svg_size(dma)
    height = round(DMA_HEIGHT * VITA)
    svg_to_image(dma, round(w * height / h), height).save(os.path.join(dst, 'Dma.png'), optimize=True)

    # Without the small (R) mark the original's badge has not got.
    with open(os.path.join(src, 'Rockstar_Games_Logo.svg'), encoding='utf-8') as f:
        rockstar = re.sub(r'<path[^>]*id="path4"[^>]*/>', '', f.read())
    w, h = svg_size(rockstar)
    height = round(ROCKSTAR_HEIGHT * VITA)
    svg_to_image(rockstar, round(w * height / h), height).save(os.path.join(dst, 'Rockstar.png'), optimize=True)


if __name__ == '__main__':
    main()
