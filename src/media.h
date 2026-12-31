#pragma once

#include <windows.h>
#include <gdiplus.h>
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace fr {

struct VideoInfo {
    int width = 0;
    int height = 0;
    double duration = 0.0;
    std::wstring path;
    std::wstring fileName;
};

struct Frame {
    Gdiplus::Bitmap* bitmap = nullptr;
    double time = 0.0;
};

enum class ImageFormat { Png, Jpeg };

struct SheetOptions {
    int columns = 0;
    int cellWidth = 360;
    bool showNumbers = true;
    bool showTime = true;
    bool light = false;
    bool fill = false;
    bool showHeader = true;
    ImageFormat format = ImageFormat::Png;
};

struct DecodeResult {
    bool ok = false;
    bool cancelled = false;
    std::wstring error;
    VideoInfo info;
    std::vector<Frame> frames;
};

using ProgressFn = std::function<bool(int done, int total)>;

bool ProbeVideo(const std::wstring& path, VideoInfo& info);
DecodeResult DecodeVideoFrames(const std::wstring& path, int count, ProgressFn progress, double rangeStart = 0.0,
                              double rangeEnd = 0.0);
Gdiplus::Bitmap* RenderSheet(const std::vector<Frame>& frames, const VideoInfo& info, const std::wstring& baseName,
                             const SheetOptions& opt, int& outCols, int& outRows);
Gdiplus::Bitmap* ScaleBitmap(Gdiplus::Bitmap* src, int width, int height);
bool EncodeBitmap(Gdiplus::Bitmap* bmp, ImageFormat format, std::vector<uint8_t>& out, ULONG jpegQuality = 92);
bool WriteAllBytes(const std::wstring& path, const std::vector<uint8_t>& data);
bool BuildZip(const std::vector<std::pair<std::wstring, std::vector<uint8_t>>>& files, std::vector<uint8_t>& out);
void FreeFrames(std::vector<Frame>& frames);
int AutoColumns(int n);
std::wstring FormatTime(double seconds);
std::wstring FormatClock(double seconds, double duration);
std::wstring FormatBytes(uint64_t bytes);
std::wstring BaseName(const std::wstring& path);
std::wstring FileNameOf(const std::wstring& path);
std::wstring FormatString(const wchar_t* fmt, ...);

}
