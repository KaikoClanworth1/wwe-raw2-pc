"""The port's own drawn icon, port/icon/raw2.ico (both programs as shipped; the disc's logo replaces it at
install, docs/icon.md). Nothing in it comes from the game: a red ball, a steel bar, a 2.   python port/icon/make_icon.py"""
import os
from PIL import Image, ImageDraw, ImageFont
K = 8
def draw(n):
    m = n * K if n < 128 else n * 4
    im = Image.new('RGBA', (m, m)); p = im.load(); R = m / 2
    for y in range(m):
        for x in range(m):
            X, Y = (x + .5 - R) / R, (y + .5 - R) / R; q = X * X + Y * Y
            if q < 1:
                l = max(0, -.35 * X - .45 * Y + .82 * (1 - q) ** .5)
                p[x, y] = (min(255, int(60 + 185 * l ** 1.2)), int(8 + 18 * l), int(12 + 16 * l), 255)
    d = ImageDraw.Draw(im)
    if n >= 32:                                         # the steel bar behind the figure
        for i in range(int(m * .20)):
            t = i / (m * .20); c = int(190 - 100 * t)
            y = int(m * .40) + i; half = (max(0, R * R - (y - R) ** 2)) ** .5
            d.line((R - half, y, R + half, y), fill=(c, c + 4, c + 10, 255))
    f = ImageFont.truetype('C:/Windows/Fonts/ariblk.ttf', int(m * (.80 if n >= 32 else .92)))
    t = Image.new('L', (m, m)); ImageDraw.Draw(t).text((R, R), '2', font=f, fill=255, anchor='mm')
    t = t.transform((m, m), Image.AFFINE, (1, .18, -.18 * R, 0, 1, 0), Image.BICUBIC)
    o = int(m * .022)
    im.paste((15, 12, 14, 255), (o, o), t); im.paste((15, 12, 14, 255), (-o, 0), t)
    im.paste((245, 246, 248, 255), (0, 0), t)
    a = Image.new('L', (m, m)); ImageDraw.Draw(a).ellipse((0, 0, m - 1, m - 1), fill=255); im.putalpha(a)
    return im.resize((n, n), Image.BOX)
S = (16, 20, 24, 32, 40, 48, 64, 128, 256)
L = [draw(n) for n in S]
out = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'raw2.ico')
L[-1].save(out, sizes=[(n, n) for n in S], append_images=L[:-1])
