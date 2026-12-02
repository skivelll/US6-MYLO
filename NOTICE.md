# Source and dependencies

The combined MYLO firmware and application are distributed under GPL-3.0-only;
see LICENSE. LILYGO board wiring and initialization are adapted from
Xinyuan-LilyGO/T-CameraPlus-S3 commit
`d2d6d36194569706c4a48b54d5af7b7d81f6592c`.
The original license is also retained in firmware/LICENSE-LILYGO.txt.

Third-party components retain their own licenses:

- QR-Code-generator by Project Nayuki, bundled with pinned LVGL 8.3.11:
  MIT license retained in third_party/QR-generator-LICENSE.txt.

- stb JPEG implementation, commit `6b5799bae8a1fe3792691ef4b72ae26434c3e799`:
  third_party/stb/LICENSE, public-domain/MIT dual license.
- LVGL 8.3.11, commit `74d0a816a440eea53e030c4f1af842a94f7ce3d3`: MIT,
  downloaded by tools/bootstrap_ui.py or PlatformIO; copied with desktop package.
- SDL2 2.30.11: zlib license, downloaded with verified SHA256;
  SDL2.dll and license accompany the Windows simulator.
- IBM 3270 font: copyright and SIL Open Font License in assets/fonts/;
  generated embedded subset is ui/mylo_font.c.
- Arduino_GFX 1.3.7, JPEGDEC 1.2.8, Arduino-ESP32 2.0.14 and its bundled
  drivers: original notices retained in PlatformIO package/library downloads.
- OV5640 AF headers/source: original public-domain notice retained in
  firmware/af/; initialization command code is documented in that source.

Dependencies live in .tools/ or .pio/ except the explicitly vendored stb headers,
AF source, generated font and board configuration. Source archives of this
repository include the pinned build instructions; native binaries must travel
with the applicable license texts and a corresponding source revision.
