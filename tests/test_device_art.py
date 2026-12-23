"""Headless regression checks for the shared web-reference desktop artwork."""
import pathlib
import sys
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1] / 'emulator'))
from PIL import Image
from simulator_device import (DEVICE_SIZE, SCREEN_AT, SCREEN_SIZE, WHEEL, RADIUS,
                              BUTTON_OFFSET, SHELL_FINISHES, FACE_ASSET,
                              enclosure, device_frame, outline_mask, wheel_button)
from device_view import DeviceView

assert FACE_ASSET.is_file(), 'Desktop asset missing from package'
assert SCREEN_SIZE == (375, 320)
assert all(v % 2 == 0 for v in DEVICE_SIZE)
x, y = SCREEN_AT
w, h = SCREEN_SIZE
assert x + w <= DEVICE_SIZE[0] and y + h < WHEEL[1] - RADIUS
screen = Image.new('RGB', SCREEN_SIZE, '#36a1c8')
view = DeviceView('#171d2c')
colors = set()
for finish in SHELL_FINISHES:
    frame, mask = enclosure(finish)
    assert frame.size == DEVICE_SIZE and mask.size == SCREEN_SIZE
    colors.add(frame.tobytes())
    capture = device_frame(screen, finish)
    assert capture.getpixel((x + w // 2, y + h // 2)) == (54, 161, 200)
    assert frame.getpixel((x + w // 2, y + h // 2)) == (8, 9, 11)
    for size in (DEVICE_SIZE, (234, 372), (702, 1116)):
        body = view.shell(size, finish)
        image, (sx, sy) = view.screen(size, finish, screen)
        assert body.size == size and image.getpixel((image.width // 2, image.height // 2)) == (54, 161, 200)
        assert sx >= 0 and sy >= 0 and sx + image.width <= size[0] and sy + image.height <= size[1]
assert len(colors) == len(SHELL_FINISHES), 'Shell finishes should be visually distinct'
assert outline_mask().getpixel((0, 0)) == 0
cx, cy = WHEEL
for dx, dy, expected in [(0, 0, 'center'), (0, -BUTTON_OFFSET, 'up'),
                         (0, BUTTON_OFFSET, 'down'), (-BUTTON_OFFSET, 0, 'left'),
                         (BUTTON_OFFSET, 0, 'right'), (RADIUS + 1, 0, None)]:
    assert wheel_button(cx + dx, cy + dy) == expected
print('PASS all nine reference-art finishes, native screen overlay, scaled view, silhouette and wheel hitboxes')
