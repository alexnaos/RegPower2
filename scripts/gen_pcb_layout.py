#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
Генератор эскиза несущей платы RegPower2: ESP32-C3 SuperMini + OLED + энкодер.
Модуль AC Dimmer — отдельно, подключается 4-проводным кабелем (SELV).

Рисует два файла в docs/pcb/:
  carrier-layout.png  — картинка в масштабе (10 px/мм)
  carrier-layout.svg  — тот же чертёж в SVG (1 ед. = 1 мм), для печати/правки

Посадочные размеры взяты по типовым модулям и помечены как «проверить по факту»:
  ESP32-C3 SuperMini   ~22.5 x 18 мм, 2x8 выводов, шаг 2.54, ряды 15.24
  OLED 0.96" (SSD1306) ~27 x 27 мм, 4 вывода 2.54
  KY-040 энкодер       ~32 x 19 мм, 5 выводов 2.54
"""
import os
from PIL import Image, ImageDraw, ImageFont

MM = 10                     # пикселей на миллиметр в PNG
BOARD_W, BOARD_H = 80, 60   # мм
R = 3                       # радиус скругления
MARGIN = 14                 # поля для размерных линий
BOTTOM = 30                 # место под подписи под платой
OUT_DIR = os.path.join("docs", "pcb")
os.makedirs(OUT_DIR, exist_ok=True)

FONT = "C:/Windows/Fonts/arial.ttf"
FONT_B = "C:/Windows/Fonts/arialbd.ttf"


def font(size, bold=False):
    try:
        return ImageFont.truetype(FONT_B if bold else FONT, size)
    except Exception:
        return ImageFont.load_default()


# name, x, y, w, h, color, big
BLOCKS = [
    ('OLED 0.96"',        6,  6, 27, 27, (210, 230, 255), True),
    ("ESP32-C3 SuperMini", 48, 2, 22.5, 18, (200, 235, 200), True),
    ("Энкодер KY-040",     6, 36, 32, 19, (255, 236, 200), True),
    ("J1 5V/GND",         62, 44, 12,  8, (240, 220, 220), False),
    ("J2 Dimmer",         68, 24,  9, 16, (240, 220, 220), False),
    ("J3 DS1821",         42, 48,  8,  8, (240, 220, 220), False),
    ("J4 I2C",            44, 28, 12,  6, (240, 220, 220), False),
]

PADS = []


def add_pads():
    # OLED: 4 вывода на нижней кромке, 2.54
    sx = 6 + (27 - 3 * 2.54) / 2
    for i in range(4):
        PADS.append((sx + i * 2.54, 33, 1.7))
    # ESP: 2 ряда по 8, шаг 2.54, между рядами 15.24
    x0 = 48 + (22.5 - 7 * 2.54) / 2
    for y in (2 + (18 - 15.24) / 2, 2 + (18 + 15.24) / 2):
        for i in range(8):
            PADS.append((x0 + i * 2.54, y, 1.7))
    # Энкодер: 5 выводов по правой кромке
    y0 = 36 + (19 - 4 * 2.54) / 2
    for i in range(5):
        PADS.append((38, y0 + i * 2.54, 1.7))
    # J1: 2 вывода 5.08
    PADS.extend([(66, 48, 1.4), (71, 48, 1.4)])
    # J2: 4 вывода 2.54
    PADS.extend([(72.5, 26 + i * 2.54, 1.4) for i in range(4)])
    # J3: 3 вывода 2.54
    PADS.extend([(43.5 + i * 2.54, 52, 1.4) for i in range(3)])
    # J4: 4 вывода 2.54
    PADS.extend([(45.5 + i * 2.54, 31, 1.4) for i in range(4)])


add_pads()
HOLES = [(5, 5), (75, 5), (5, 55), (75, 55)]
LEGEND = [
    "J1: 1=5V  2=GND",
    "J2 (dimmer): 1=3V3  2=GND  3=ZC  4=PSM   (сверху вниз)",
    "J3 (DS1821): 1=GND  2=DQ  3=3V3",
    "J4 (I2C):    1=3V3  2=GND  3=SDA  4=SCL",
]


def draw_png(path):
    W = int((BOARD_W + 2 * MARGIN) * MM)
    H = int((BOARD_H + MARGIN + BOTTOM) * MM)
    img = Image.new("RGB", (W, H), (250, 250, 250))
    d = ImageDraw.Draw(img)

    def X(x):
        return int((x + MARGIN) * MM)

    def Y(y):
        return int((y + MARGIN) * MM)

    def rr(x0, y0, x1, y1, rad, fill=None, outline=(0, 0, 0), width=2):
        d.rounded_rectangle([X(x0), Y(y0), X(x1), Y(y1)], radius=rad * MM,
                            fill=fill, outline=outline, width=width)

    rr(0, 0, BOARD_W, BOARD_H, R, fill=(238, 246, 238), outline=(20, 90, 40), width=3)

    for name, x, y, w, h, col, big in BLOCKS:
        rr(x, y, x + w, y + h, 2, fill=col, outline=(90, 90, 90), width=2)
        if big:
            f = font(12, bold=True)
            tw = d.textlength(name, font=f)
            d.text((X(x + w / 2) - tw / 2, Y(y + h / 2) - 8), name, fill=(30, 30, 30), font=f)
        else:
            f = font(9, bold=True)
            tw = d.textlength(name, font=f)
            d.text((X(x + w / 2) - tw / 2, Y(y - 3.2)), name, fill=(30, 30, 30), font=f)

    for hx, hy in HOLES:
        d.ellipse([X(hx - 1.6), Y(hy - 1.6), X(hx + 1.6), Y(hy + 1.6)],
                  fill=(255, 255, 255), outline=(0, 0, 0), width=2)

    # вал энкодера и USB-разъём ESP
    d.ellipse([X(22 - 3.5), Y(45.5 - 3.5), X(22 + 3.5), Y(45.5 + 3.5)],
              outline=(150, 90, 0), width=2)
    d.rectangle([X(56), Y(1.2), X(62.5), Y(3.2)], fill=(40, 40, 40))

    for px, py, dd in PADS:
        d.ellipse([X(px - dd / 2), Y(py - dd / 2), X(px + dd / 2), Y(py + dd / 2)],
                  fill=(60, 60, 60), outline=(0, 0, 0), width=1)

    # первый вывод каждого разъёма — квадратиком
    for px, py in [(66, 48), (72.5, 26), (43.5, 52), (45.5, 31)]:
        d.rectangle([X(px - 0.9), Y(py - 0.9), X(px + 0.9), Y(py + 0.9)],
                    fill=(60, 60, 60), outline=(0, 0, 0), width=1)

    # размеры
    f_small = font(10)
    d.line([X(0), Y(-6), X(BOARD_W), Y(-6)], fill=(0, 0, 0), width=1)
    for xx in (0, BOARD_W):
        d.line([X(xx), Y(-7.2), X(xx), Y(-4.8)], fill=(0, 0, 0), width=1)
    d.text((X(BOARD_W / 2) - 28, Y(-10)), f"{BOARD_W} мм", fill=(0, 0, 0), font=f_small)

    d.line([X(-6), Y(0), X(-6), Y(BOARD_H)], fill=(0, 0, 0), width=1)
    d.text((X(-12), Y(BOARD_H / 2)), f"{BOARD_H} мм", fill=(0, 0, 0), font=f_small)

    # подписи под платой
    d.text((X(0), Y(BOARD_H + 3)),
           "RegPower2 — несущая плата (эскиз v0.1, вид сверху, мм)",
           fill=(0, 0, 0), font=font(13, bold=True))
    d.text((X(0), Y(BOARD_H + 7.5)),
           "Только SELV: 3.3/5 В. 230 В — на отдельном модуле AC Dimmer, вне этой платы.",
           fill=(160, 0, 0), font=font(11))
    for i, line in enumerate(LEGEND):
        d.text((X(0), Y(BOARD_H + 12 + i * 3.6)), line, fill=(60, 60, 60), font=f_small)
    d.text((X(0), Y(BOARD_H + 26.5)),
           "Посадки модулей проверить по факту (ESP 2x8 / 15.24; OLED 4 пина; KY-040 5 пинов).",
           fill=(120, 120, 120), font=font(9))

    img.save(path)


def draw_svg(path):
    m = MARGIN
    W = BOARD_W + 2 * m
    H = BOARD_H + m + BOTTOM
    p = [f'<svg xmlns="http://www.w3.org/2000/svg" width="{W}mm" height="{H}mm" viewBox="0 0 {W} {H}">',
         '<rect width="100%" height="100%" fill="#fafafa"/>',
         f'<g transform="translate({m},{m})">',
         f'<rect x="0" y="0" width="{BOARD_W}" height="{BOARD_H}" rx="{R}" fill="#eef6ee" stroke="#145a28" stroke-width="0.4"/>']
    for name, x, y, w, h, col, big in BLOCKS:
        fill = "#%02x%02x%02x" % col
        p.append(f'<rect x="{x}" y="{y}" width="{w}" height="{h}" rx="2" fill="{fill}" stroke="#5a5a5a" stroke-width="0.25"/>')
        fs = 2.6 if big else 2.0
        ty = y + h / 2 + 1 if big else y - 1
        p.append(f'<text x="{x + w/2}" y="{ty}" font-family="Arial" font-size="{fs}" font-weight="bold" '
                 f'text-anchor="middle" fill="#1e1e1e">{name}</text>')
    for hx, hy in HOLES:
        p.append(f'<circle cx="{hx}" cy="{hy}" r="1.6" fill="#fff" stroke="#000" stroke-width="0.25"/>')
    p.append('<circle cx="22" cy="45.5" r="3.5" fill="none" stroke="#966000" stroke-width="0.25"/>')
    p.append('<rect x="56" y="1.2" width="6.5" height="2" fill="#282828"/>')
    for px, py, dd in PADS:
        p.append(f'<circle cx="{px}" cy="{py}" r="{dd/2}" fill="#3c3c3c" stroke="#000" stroke-width="0.12"/>')
    p.append("</g>")
    p.append(f'<text x="{m}" y="{m + BOARD_H + 5}" font-family="Arial" font-size="3" font-weight="bold">'
             f'RegPower2 — несущая плата (эскиз v0.1, вид сверху, мм)</text>')
    p.append(f'<text x="{m}" y="{m + BOARD_H + 9}" font-family="Arial" font-size="2.4" fill="#a00000">'
             f'Только SELV: 3.3/5 В. 230 В — на отдельном модуле AC Dimmer.</text>')
    for i, line in enumerate(LEGEND):
        p.append(f'<text x="{m}" y="{m + BOARD_H + 13.5 + i * 3.6}" font-family="Arial" font-size="2.2" '
                 f'fill="#3c3c3c">{line}</text>')
    p.append("</svg>")
    with open(path, "w", encoding="utf-8") as f:
        f.write("\n".join(p))


if __name__ == "__main__":
    png = os.path.join(OUT_DIR, "carrier-layout.png")
    svg = os.path.join(OUT_DIR, "carrier-layout.svg")
    draw_png(png)
    draw_svg(svg)
    print("OK:", png, svg)
