# Thermal Camera (`zoladkow_thermalcam`)

A [tinkerglass](https://github.com/tinkerglass-org/tinkerglass) mod for the DJI Goggles N3: poor man's thermal vision
goggles. A Topdon TM033 USB-C thermal camera fills the screen, with its readings at the top and a control panel at the
bottom. It does not overlay the drone's video.

![A hand in the Ironbow palette, with the hottest, coldest and middle readings above it](screenshots/view.png)

https://github.com/user-attachments/assets/c9c204d0-1968-422b-91fa-72177e1adab5

**Status: beta.** 0.4.1 worked on one pair of goggles with firmware 01.00.0900, and 0.4.6 on the same pair with 01.00.1500,
the video included.

**Made for one camera.** It was written for and tested with the Topdon TM033, sold as **Ampbank M192**, and does not work
with other models: it stays on "Plug in the thermal camera".

| | |
|---|---|
| USB ID | `2bdf:0106` when plugged in, then `2bdf:0102` ("Camera Camera") after 3 to 4 seconds; device version 4.09 |
| Video | USB Video Class, YUYV, 25 pictures a second |
| Mode used | 96x200: 96x96 raw 16-bit values, 4 rows of metadata, then the camera's own picture |

**Not for flying.** DJI's interface and its warnings are hidden while the view is open. When a
drone connects, the view closes by itself, a recording ends and is saved, and the drone's picture comes on about 0.3
seconds later than usual (tested with a drone on firmware 01.00.1500).

## Using it

Open **Thermal Camera** in the tinkerglass menu and plug the camera into the goggles, in either order. The camera takes
about 5 seconds. The goggles have one USB port, so there is no charging and no PC meanwhile.

| Button | Without the panel | In the panel |
|---|---|---|
| OK | opens the panel | next value |
| Left, Right | palette | next setting |
| Up, Down | | value |
| Back | closes the view | closes the panel |

- **Palette**: white hot, black hot, ironbow, rainbow, hot spots (grey, the hottest part in colour).
- **Range**: Auto follows the scene; Locked keeps the colours where they are.
- **View**: Fit shows the whole square picture; Fill uses the whole screen and cuts 44 % of it, at the top and bottom;
  Stretch shows all of it on the whole screen, 1.8 times too wide.
- **Markers**: Off, Fast or Slow. Red is the hottest place, blue the coldest, white the middle. They and the readings are
  averaged over about 0.2 s, or 1 s with Slow.
- **Readings**: raw, °C or °F.
- **Smoothing**, **Rotate**, **Mirror** and **Picture** (frozen).
- **Video**: OK starts and stops a recording. A red dot and the time at the top show that it runs.

All but Range, Picture and Video are kept.

**Video** is made by DJI's own recorder: a `DJI_nnnn.MOV` on the SD card, of all that the screen shows, so with the readings
and, while it is open, the panel. There is no sound. A recording ends when the view is closed or the camera unplugged.

**Degrees are estimates**, good to about 3 °C up to body heat and 5 °C for hot things, on dull surfaces, water and skin.
Shiny metal and glass reflect what is around them and read wrong. They were worked out with one camera, from ice water and
water at 39.8 °C; boiling water then read about 97. The camera drifts by some 9 °C as it warms up, which the mod corrects
with a value the camera sends along. Below -30 and above 110 °C only `<` or `>` is shown. Readings are means of 3x3 pixels,
over the part of the picture that is shown. Not for medical use or safety.

**To fit them to your camera**, let it run for 10 minutes, set Readings to Raw and note MID on well-stirred ice water and on
boiling water. Enter both in the mod's settings, **Water freezing point** and **Water boiling point**. This is for other units of the same
model: a different model sends its picture in another way and needs code.

The goggles are kept awake while the view is open, also when they are taken off: close it to save the battery. Without a
picture from the camera they may sleep after 5 minutes.

**With GoggleCam installed**, switch its live preview off first: it opens the first USB camera it finds, so it can take the
thermal camera.

## How it works

`view` reads the camera's 96x200 mode through the kernel's `uvcvideo` driver: raw 16-bit values, 25 times a second. It
does the range, palettes and scaling itself and draws with tinkerglass's UI toolkit,
a copy with a faster conversion ([toolkit](toolkit/README.md)). It uses standard video calls only
and never touches the camera's vendor controls. `ui/hook.c` runs in DJI's UI and keeps its idle manager awake;
`ui/record.c` there starts and stops DJI's recorder. For a recording it sets the recorder's frame rate to the panel's 59.94 Hz
and its source to the display, and gives back what DJI had.

Tests: see the top of [test/thermalcam.test.ts](test/thermalcam.test.ts).

## Credits

[GoggleCam](https://github.com/LAP87/tinkerglass-mod-gogglecam) by LAP87 showed that a USB camera works on the N3; the
way to open one is from there (MIT, see [THIRD-PARTY-NOTICES](THIRD-PARTY-NOTICES)). How to use DJI's recorder without a
drone is from GoggleCam's and [Analog](https://github.com/tinkerglass-org/tinkerglass-mod-analog)'s recording code.

License: AGPL-3.0-or-later, see [LICENSE](LICENSE) and [NOTICE](NOTICE).
