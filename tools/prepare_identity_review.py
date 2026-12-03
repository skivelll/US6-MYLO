"""Compose review media from the real LVGL framebuffer dumps (requires Pillow)."""
from pathlib import Path
from PIL import Image

ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / 'build'


def main():
    names = ['identity_menu', 'ui_real_viewfinder', 'ui_real_filter']
    sheet = Image.new('RGB', (720, 240), '#F8EDF2')
    for i, name in enumerate(names):
        with Image.open(BUILD / (name + '.bmp')) as frame:
            sheet.paste(frame.convert('RGB'), (i * 240, 0))
    sheet.resize((1080, 360), Image.Resampling.NEAREST).save(BUILD / 'identity-screens.png')
    frames = []
    for index in range(40):
        frame = Image.new('RGB', (480, 240), '#F8EDF2')
        for column, name in enumerate(('large', 'small')):
            with Image.open(BUILD / f'identity_{name}_frame_{index:02d}.bmp') as source:
                frame.paste(source.convert('RGB'), (column * 240, 0))
        frames.append(frame.resize((960, 480), Image.Resampling.NEAREST))
    # GIF uses 10ms units: alternate 90/100ms to retain the true 3840ms cycle.
    durations = [100 if index % 5 < 3 else 90 for index in range(40)]
    frames[0].save(BUILD / 'identity-loaders.gif', save_all=True, append_images=frames[1:],
                   duration=durations, loop=0, disposal=2)
    print(BUILD / 'identity-screens.png')
    print(BUILD / 'identity-loaders.gif')


if __name__ == '__main__':
    main()
