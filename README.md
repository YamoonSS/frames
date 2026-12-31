# Frames

Frames is a small desktop tool for Windows that turns a video into a numbered frame sheet. It picks evenly spaced moments across the video, or across a time range you choose, captures one frame at each moment, and lays them out in a single contact sheet with the frame number and timestamp. Every captured frame can also be exported as a separate image inside a ZIP archive.

Everything runs locally on your PC. No files are uploaded anywhere.

Version 1.5.

![Frames main window with a generated frame sheet](docs/screenshot.png)

## Features

- Choose 2 to 40 frames, spread evenly over the full video or over a custom time range.
- Drag the two handles on the time range bar to keep only the part of the video you need. Double-click the bar to go back to the full video.
- One numbered contact sheet with the time of each frame. Numbers and timestamps can be turned off.
- Columns: automatic or fixed from 2 to 6.
- Frame width: 200, 280, 360 or 480 pixels.
- Cells follow the shape of the video. Turn on "Fill cells" to crop each frame so it fills its cell completely, or leave it off to keep the whole frame with letterboxing.
- The sheet header can be hidden for a clean grid without title and file name.
- Dark or light sheet background.
- Save the sheet as PNG or JPEG, with JPEG quality from 80% to 100%.
- Export all captured frames as separate PNG or JPEG files in one ZIP archive.
- Drop a video file anywhere on the window to open it.
- Cancel a running extraction at any time.
- Works offline.

## Requirements

- Windows 10 or Windows 11, 64-bit.
- Video decoding uses Media Foundation, which is built into Windows. MP4 (H.264), MOV, WMV and AVI files usually work. Some containers and codecs, such as MKV with certain audio tracks or WebM, may need extra codecs from the Microsoft Store or may not be supported.

## Download

A ready-to-run build is included in this repository:

    release/Frames.exe

## Usage

1. Run `release/Frames.exe`.
2. Click "Open video" and pick a video file, drop a file on the window, or pass the path on the command line.
3. Set the number of frames, columns, frame width, image format, JPEG quality and the switches you want.
4. Optionally drag the handles on the "Time range" bar under the preview to extract only a part of the video. The bar shows the selected range; click "Extract frames" to apply it.
5. Click "Extract frames".
6. Use "Save sheet" to save the contact sheet, or "Export ZIP" to save every frame separately.

You can also pass a video path to open it directly:

    Frames.exe "C:\videos\holiday.mp4"

## Command line

Frames can generate a sheet without opening a window, which is useful for scripts and batch jobs:

    Frames.exe --batch <video> <sheet.png|sheet.jpg> [options]

Options:

| Option | Description |
|---|---|
| `--frames N` | Number of frames, 2 to 40. Default is 12. |
| `--cols N` | Columns, 2 to 6, or `auto`. Default is auto. |
| `--width N` | Frame width in pixels, 100 to 1200. Default is 360. |
| `--start T` | Start of the time range, in seconds or as mm:ss or hh:mm:ss. Default is the beginning. |
| `--end T` | End of the time range, in seconds or as mm:ss or hh:mm:ss. Default is the end of the video. |
| `--quality N` | JPEG quality, 50 to 100. Default is 92. |
| `--fill` | Crop frames to fill their cells. |
| `--no-numbers` | Do not draw frame numbers. |
| `--no-time` | Do not draw timestamps. |
| `--no-header` | Do not draw the sheet header. |
| `--light` | Use the light sheet background. |
| `--jpeg` | Write JPEG instead of PNG. |
| `--zip <file>` | Also write each frame as a separate file in a ZIP archive. |

Example:

    Frames.exe --batch clip.mp4 sheet.jpg --frames 16 --cols 4 --start 0:10 --end 1:30 --quality 90 --fill --zip frames.zip

The exit code is 0 on success, 1 when the video cannot be read, and 2 for invalid options or an invalid time range.

## Build from source

Requirements:

- Visual Studio 2019 or newer with the Desktop development with C++ workload.
- CMake 3.20 or newer.

Build with CMake:

    cmake -S . -B build -A x64
    cmake --build build --config Release

The result is `build/Release/Frames.exe`. The executable carries version information (1.5.0) in its file properties.

## Project structure

    src/main.cpp      Window, custom drawn interface, time range bar, dialogs and command line mode
    src/media.cpp     Frame extraction, sheet rendering, PNG/JPEG encoding and ZIP writer
    src/media.h       Shared declarations
    src/frames.rc     Version resource for the executable
    CMakeLists.txt    Build script
    release/          Prebuilt executable (version 1.5)
    docs/             Screenshot
    LICENSE           MIT license

## How it works

- Videos are decoded with Media Foundation and converted to RGB frames.
- Frames are captured near the middle of each evenly spaced time slot inside the selected time range.
- Cells follow the video aspect ratio. With Fill cells, each frame is cropped around its center; without it, the whole frame is shown with letterboxing.
- The sheet is drawn with GDI+ and encoded to PNG or JPEG using the built-in Windows image encoders.
- The ZIP archive is written by a small built-in writer, so no external libraries are needed.
- The interface is drawn directly with GDI+, so there are no third-party UI dependencies.

## Limitations

- Output depends on the codecs installed on the system.
- Rotation metadata of some phone videos may be ignored.
- Very long videos may take a while to process because each frame is located by seeking.
- The time range handles snap to steps that depend on video length: 0.1 s for clips up to 15 s, 0.5 s up to 45 s, 1 s up to 3 minutes, 5 s up to 10 minutes and 15 s for longer videos. Exact trimming is available from the command line.
- Protected or DRM video files cannot be decoded.

## License

MIT. See [LICENSE](LICENSE).
