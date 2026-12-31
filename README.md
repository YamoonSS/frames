# Frames

Frames is a small desktop tool for Windows that turns a video into a numbered frame sheet. It picks evenly spaced moments across the whole video, captures one frame at each moment, and lays them out in a single contact sheet with the frame number and timestamp. Every captured frame can also be exported as a separate image inside a ZIP archive.

Everything runs locally on your PC. No files are uploaded anywhere.

![Frames main window with a generated frame sheet](docs/screenshot.png)

## Features

- Choose 2 to 40 frames, spread evenly over the full video duration.
- One numbered contact sheet with the time of each frame. Numbers and timestamps can be turned off.
- Columns: automatic or fixed from 2 to 6.
- Frame width: 200, 280, 360 or 480 pixels.
- Dark or light sheet background.
- Save the sheet as PNG or JPEG.
- Export all captured frames as separate PNG or JPEG files in one ZIP archive.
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
2. Click "Open video" and pick a video file, or pass the path on the command line.
3. Set the number of frames, columns, frame width, format and background.
4. Click "Extract frames".
5. Use "Save sheet" to save the contact sheet, or "Export frames as ZIP" to save every frame separately.

You can also drop a video path onto the executable to open it directly:

    Frames.exe "C:\videos\holiday.mp4"

## Command line

Frames can generate a sheet without opening a window, which is useful for scripts and batch jobs:

    Frames.exe --batch <video> <sheet.png|sheet.jpg> [options]

Options:

| Option | Description |
|---|---|
| `--frames N` | Number of frames, 2 to 40. Default is 12. |
| `--cols N` | Columns, 2 to 6, or `auto`. Default is auto. |
| `--width N` | Frame width in pixels. Default is 360. |
| `--no-numbers` | Do not draw frame numbers. |
| `--no-time` | Do not draw timestamps. |
| `--light` | Use the light sheet background. |
| `--jpeg` | Write JPEG instead of PNG. |
| `--zip <file>` | Also write each frame as a separate file in a ZIP archive. |

Example:

    Frames.exe --batch clip.mp4 sheet.jpg --frames 16 --cols 4 --jpeg --zip frames.zip

The exit code is 0 on success and non-zero on failure.

## Build from source

Requirements:

- Visual Studio 2019 or newer with the Desktop development with C++ workload.
- CMake 3.20 or newer.

Build with CMake:

    cmake -S . -B build -A x64
    cmake --build build --config Release

The result is `build/Release/Frames.exe`.

## Project structure

    src/main.cpp      Window, custom drawn interface, dialogs and command line mode
    src/media.cpp     Frame extraction, sheet rendering, PNG/JPEG encoding and ZIP writer
    src/media.h       Shared declarations
    CMakeLists.txt    Build script
    release/          Prebuilt executable
    docs/             Screenshot
    LICENSE           MIT license

## How it works

- Videos are decoded with Media Foundation and converted to RGB frames.
- Frames are captured near the middle of each evenly spaced time slot.
- The sheet is drawn with GDI+ and encoded to PNG or JPEG using the built-in Windows image encoders.
- The ZIP archive is written by a small built-in writer, so no external libraries are needed.
- The interface is drawn directly with GDI+, so there are no third-party UI dependencies.

## Limitations

- Output depends on the codecs installed on the system.
- Rotation metadata of some phone videos may be ignored.
- Very long videos may take a while to process because each frame is located by seeking.
- Protected or DRM video files cannot be decoded.

## License

MIT. See [LICENSE](LICENSE).
