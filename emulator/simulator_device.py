# mypy: disable-error-code="import-not-found,import-untyped"
"""Draw the Q2 desktop enclosure and interpret its circular touch wheel."""

import math
from dataclasses import dataclass
from functools import lru_cache
from pathlib import Path

from PIL import Image, ImageColor, ImageDraw, ImageChops, ImageOps

# Match the reference web bezel, retaining the native 375x320 LCD.
DEVICE_SIZE = (468, 744)
SCREEN_AT = (46, 47)
SCREEN_SIZE = (375, 320)
SCREEN_CORNER = 13
WHEEL = (234, 566)
RADIUS = 148
CENTRE = 53
BUTTON_OFFSET = 104
FACE_SIZE = (342, 544)
FACE_CROP = (770, 43, 1112, 587)
FACE_ASSET = Path(__file__).resolve().with_name('q2-face.png')
DETENT = math.pi / 9
DEFAULT_SHELL = 'Orange'


@dataclass(frozen=True)
class ShellFinish:
    top: str
    bottom: str
    trim: str
    wheel_shadow: str
    center: str
    center_edge: str
    center_glint: str
    wheel: str = '#ded0be'
    wheel_edge: str = '#fff0dc'
    wheel_ink: str = '#675951'


SHELL_FINISHES = {
    'Silver': ShellFinish('#d6d9dc', '#8b9299', '#eef1f4', '#727a83', '#a9b0b8',
                          '#67717a', '#dbe0e6', '#e1e3e6', '#f8fafc', '#525b63'),
    'Black': ShellFinish('#44474c', '#1e2024', '#676b71', '#121318', '#26292f',
                          '#14161a', '#5d626c', '#363940', '#5c6067', '#d0d2d6'),
    'Orange': ShellFinish('#bb6034', '#7c3515', '#ce8b67', '#6c3928', '#8f442d',
                           '#5d3027', '#cf8057'),
    'Champagne Gold': ShellFinish('#d8bb87', '#a98855', '#f3dcad', '#8e7049', '#b79a66',
                                 '#816342', '#edd3a1', '#e7d8be', '#fff4db', '#69553b'),
    # The two finishes added later: a black wheel, its center in the shell's color
    'Blue': ShellFinish('#abbef2', '#7d95d6', '#cdd9fb', '#566ba6', '#90a6e6',
                        '#6077b8', '#c6d3f8', '#1b1b1f', '#35353b', '#dcdce0'),
    'Wine Red': ShellFinish('#7c3b4e', '#4a1e2c', '#9c586b', '#2a1018', '#6f3446',
                            '#431a26', '#99596d', '#17171a', '#2f2f34', '#d2d2d6'),
    # As in the web emulator (web/runtime/player.css); the first two after Shanling's pictures of them
    'Mountain Green': ShellFinish('#647b5e', '#33472f', '#8ba084', '#1e2b1b', '#60775b',
                                  '#3d5038', '#879c80', '#e6e6e4', '#fbfbfa', '#6f736d'),
    'Burgundy': ShellFinish('#8a5c5b', '#4f2e2d', '#ab807d', '#2c1817', '#845a59',
                            '#553433', '#ad8381', '#232322', '#3d3b3b', '#c4c0c0'),
    'Red': ShellFinish('#c8202f', '#7a0f1a', '#e4606b', '#450810', '#b81c2a',
                       '#740e18', '#e5626d', '#17171a', '#2f2f34', '#d2d2d6'),
}


def wheel_button(x, y):
    dx, dy = x - WHEEL[0], y - WHEEL[1]
    distance = math.hypot(dx, dy)
    if distance > RADIUS:
        return None
    if distance < CENTRE:
        return 'center'
    if abs(dx) > abs(dy):
        return 'right' if dx > 0 else 'left'
    return 'down' if dy > 0 else 'up'


def wheel_angle(x, y):
    return math.atan2(y - WHEEL[1], x - WHEEL[0])


def wheel_delta(previous, angle):
    return (angle - previous + math.pi) % math.tau - math.pi


def _tone(gray, stops):
    """Map original shading to a finish without flattening highlights."""
    points = [(v, ImageColor.getrgb(color)) for v, color in stops]
    channels = [[], [], []]
    for value in range(256):
        lo, hi = next((a, b) for a, b in zip(points, points[1:]) if a[0] <= value <= b[0])
        t = (value - lo[0]) / (hi[0] - lo[0])
        for ch, table in enumerate(channels):
            table.append(round(lo[1][ch] + t * (hi[1][ch] - lo[1][ch])))
    return Image.merge('RGB', tuple(gray.point(table) for table in channels))


def _ellipse_mask(box):
    mask = Image.new('L', FACE_SIZE)
    ImageDraw.Draw(mask).ellipse(box, fill=255)
    return mask


@lru_cache(maxsize=len(SHELL_FINISHES))
def reference_face(shell):
    """Crop the shared web artwork and remove the sample LCD before resizing."""
    finish = SHELL_FINISHES[shell]
    with Image.open(FACE_ASSET) as source:
        frame = source.convert('RGB').crop(FACE_CROP)
    ImageDraw.Draw(frame).rounded_rectangle((32, 33, 308, 269), radius=10, fill='#08090b')
    if shell == 'Black':
        return frame
    gray = ImageOps.grayscale(frame)
    body = Image.new('L', FACE_SIZE, 255)
    ImageDraw.Draw(body).rounded_rectangle((19, 19, 322, 282), radius=37, fill=0)
    wheel = _ellipse_mask((63, 306, 278, 521))
    body = ImageChops.subtract(body, wheel)
    paint = _tone(gray, [(0, '#000000'), (24, finish.wheel_shadow), (54, finish.bottom),
                         (96, finish.top), (155, finish.trim), (255, '#ffffff')])
    frame = Image.composite(paint, frame, body)
    light_wheel = sum(ImageColor.getrgb(finish.wheel)) > 390
    if light_wheel:
        wheel_stops = [(0, finish.wheel_shadow), (30, finish.wheel_shadow),
                       (54, finish.wheel), (94, finish.wheel_edge),
                       (150, finish.wheel_ink), (255, finish.wheel_ink)]
    else:
        wheel_stops = [(0, '#000000'), (30, finish.wheel_shadow),
                       (54, finish.wheel), (94, finish.wheel_edge),
                       (150, finish.wheel_ink), (255, '#ffffff')]
    frame = Image.composite(_tone(gray, wheel_stops), frame, wheel)
    center = _ellipse_mask((132, 376, 208, 453))
    center_paint = _tone(gray, [(0, '#000000'), (30, finish.center_edge),
                               (66, finish.center), (112, finish.center_glint),
                               (255, '#ffffff')])
    return Image.composite(center_paint, frame, center)


def outline_mask(size=DEVICE_SIZE):
    """Shared transparent silhouette for window, screenshots and video."""
    w, h = size
    mask = Image.new('L', size)
    ImageDraw.Draw(mask).rounded_rectangle((max(0, round(w / 342)), 0,
                                            w - 1 - round(w / 342), h - 1),
                                           radius=round(w * 0.18), fill=255)
    return mask


def shell_art(shell, size):
    frame = reference_face(shell).resize(size, Image.LANCZOS)
    return frame, outline_mask(size)


@lru_cache(maxsize=len(SHELL_FINISHES))
def enclosure(shell=DEFAULT_SHELL):
    frame, _ = shell_art(shell, DEVICE_SIZE)
    mask = Image.new('L', SCREEN_SIZE)
    ImageDraw.Draw(mask).rounded_rectangle((0, 0, SCREEN_SIZE[0]-1, SCREEN_SIZE[1]-1),
                                           SCREEN_CORNER, fill=255)
    return frame, mask


def device_frame(screen, shell=DEFAULT_SHELL):
    frame, mask = enclosure(shell)
    result = frame.copy()
    result.paste(screen, SCREEN_AT, mask)
    return result
