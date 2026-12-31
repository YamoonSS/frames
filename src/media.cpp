#include "media.h"

#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <shlwapi.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <cwchar>

#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mfreadwrite.lib")
#pragma comment(lib, "mfuuid.lib")
#pragma comment(lib, "gdiplus.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "shlwapi.lib")

using Microsoft::WRL::ComPtr;
using namespace Gdiplus;

namespace fr {

static Color Rgb(uint32_t hex) {
    return Color(255, (BYTE)((hex >> 16) & 0xff), (BYTE)((hex >> 8) & 0xff), (BYTE)(hex & 0xff));
}

std::wstring FormatString(const wchar_t* fmt, ...) {
    wchar_t buf[1024];
    va_list args;
    va_start(args, fmt);
    _vsnwprintf_s(buf, _countof(buf), _TRUNCATE, fmt, args);
    va_end(args);
    return std::wstring(buf);
}

std::wstring FileNameOf(const std::wstring& path) {
    size_t pos = path.find_last_of(L"\\/");
    return pos == std::wstring::npos ? path : path.substr(pos + 1);
}

std::wstring BaseName(const std::wstring& path) {
    std::wstring name = FileNameOf(path);
    size_t dot = name.find_last_of(L'.');
    if (dot != std::wstring::npos && dot > 0) name = name.substr(0, dot);
    for (wchar_t& c : name) {
        if (c == L'<' || c == L'>' || c == L':' || c == L'"' || c == L'/' || c == L'\\' || c == L'|' || c == L'?') c = L'_';
    }
    if (name.empty()) name = L"video";
    return name;
}

std::wstring FormatTime(double seconds) {
    if (!(seconds > 0.0)) seconds = 0.0;
    long long total = (long long)std::floor(seconds);
    long long h = total / 3600, m = (total % 3600) / 60, s = total % 60;
    if (h > 0) return FormatString(L"%lld:%02lld:%02lld", h, m, s);
    return FormatString(L"%02lld:%02lld", m, s);
}

std::wstring FormatClock(double seconds, double duration) {
    if (!(seconds > 0.0)) seconds = 0.0;
    if (duration >= 120.0) return FormatTime(seconds);
    long long total = (long long)std::floor(seconds);
    const long long m = total / 60;
    if (duration >= 30.0) return FormatString(L"%lld:%02lld", m, total % 60);
    double s = seconds - (double)(m * 60);
    if (s > 59.9) s = 59.9;
    if (s < 0.0) s = 0.0;
    return FormatString(L"%lld:%04.1f", m, s);
}

std::wstring FormatBytes(uint64_t bytes) {
    if (bytes < 1024) return FormatString(L"%llu bytes", (unsigned long long)bytes);
    if (bytes < 1024ull * 1024) return FormatString(L"%.1f KB", bytes / 1024.0);
    if (bytes < 1024ull * 1024 * 1024) return FormatString(L"%.1f MB", bytes / (1024.0 * 1024.0));
    return FormatString(L"%.2f GB", bytes / (1024.0 * 1024.0 * 1024.0));
}

int AutoColumns(int n) {
    if (n <= 4) return 2;
    if (n <= 9) return 3;
    if (n <= 16) return 4;
    return 5;
}

void FreeFrames(std::vector<Frame>& frames) {
    for (Frame& f : frames) {
        delete f.bitmap;
        f.bitmap = nullptr;
    }
    frames.clear();
}

static bool OpenReader(const std::wstring& path, IMFSourceReader** out) {
    ComPtr<IMFSourceReader> reader;
    ComPtr<IMFAttributes> attrs;
    MFCreateAttributes(&attrs, 1);
    if (attrs) attrs->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
    if (FAILED(MFCreateSourceReaderFromURL(path.c_str(), attrs.Get(), &reader))) return false;
    if (FAILED(reader->SetStreamSelection((DWORD)MF_SOURCE_READER_ALL_STREAMS, FALSE))) return false;
    if (FAILED(reader->SetStreamSelection((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, TRUE))) return false;
    *out = reader.Detach();
    return true;
}

static double ReadDuration(IMFSourceReader* reader) {
    PROPVARIANT var;
    PropVariantInit(&var);
    double dur = 0.0;
    if (SUCCEEDED(reader->GetPresentationAttribute((DWORD)MF_SOURCE_READER_MEDIASOURCE, MF_PD_DURATION, &var))) {
        if (var.vt == VT_UI8) dur = (double)var.uhVal.QuadPart / 1e7;
        else if (var.vt == VT_I8) dur = (double)var.hVal.QuadPart / 1e7;
    }
    PropVariantClear(&var);
    return dur;
}

bool ProbeVideo(const std::wstring& path, VideoInfo& info) {
    ComPtr<IMFSourceReader> reader;
    if (!OpenReader(path, &reader)) return false;
    double dur = ReadDuration(reader.Get());
    ComPtr<IMFMediaType> native;
    if (FAILED(reader->GetNativeMediaType((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, &native))) return false;
    UINT32 w = 0, h = 0;
    if (FAILED(MFGetAttributeSize(native.Get(), MF_MT_FRAME_SIZE, &w, &h))) return false;
    if (w == 0 || h == 0) return false;
    info.width = (int)w;
    info.height = (int)h;
    info.duration = dur;
    info.path = path;
    info.fileName = FileNameOf(path);
    return true;
}

static void CurrentSize(IMFSourceReader* reader, int& w, int& h) {
    ComPtr<IMFMediaType> cur;
    UINT32 cw = 0, ch = 0;
    if (SUCCEEDED(reader->GetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, &cur))) {
        MFGetAttributeSize(cur.Get(), MF_MT_FRAME_SIZE, &cw, &ch);
    }
    if (cw && ch) {
        w = (int)cw;
        h = (int)ch;
    }
}

static Bitmap* SampleToBitmap(IMFSample* sample, int w, int h) {
    if (!sample || w <= 0 || h <= 0) return nullptr;
    ComPtr<IMFMediaBuffer> buffer;
    if (FAILED(sample->ConvertToContiguousBuffer(&buffer))) return nullptr;

    const BYTE* scan0 = nullptr;
    LONG pitch = 0;
    bool locked2d = false;
    ComPtr<IMF2DBuffer> buffer2d;
    if (SUCCEEDED(buffer.As(&buffer2d))) {
        BYTE* p = nullptr;
        if (SUCCEEDED(buffer2d->Lock2D(&p, &pitch))) {
            scan0 = p;
            locked2d = true;
        }
    }
    if (!locked2d) {
        BYTE* p = nullptr;
        DWORD len = 0;
        if (FAILED(buffer->Lock(&p, nullptr, &len))) return nullptr;
        scan0 = p;
        pitch = (LONG)(w * 4);
    }

    const int rowPitch = (int)(pitch < 0 ? -pitch : pitch);
    const bool bottomUp = pitch > 0;
    Bitmap* bmp = new Bitmap(w, h, PixelFormat32bppPARGB);
    BitmapData bd;
    Rect rc(0, 0, w, h);
    if (bmp->LockBits(&rc, ImageLockModeWrite, PixelFormat32bppPARGB, &bd) != Ok) {
        if (locked2d) buffer2d->Unlock2D();
        else buffer->Unlock();
        delete bmp;
        return nullptr;
    }
    for (int y = 0; y < h; y++) {
        const BYTE* src = scan0 + (size_t)(bottomUp ? (h - 1 - y) : y) * rowPitch;
        BYTE* dst = (BYTE*)bd.Scan0 + (size_t)y * bd.Stride;
        memcpy(dst, src, (size_t)w * 4);
        for (int x = 3; x < w * 4; x += 4) dst[x] = 255;
    }
    bmp->UnlockBits(&bd);
    if (locked2d) buffer2d->Unlock2D();
    else buffer->Unlock();
    return bmp;
}

DecodeResult DecodeVideoFrames(const std::wstring& path, int count, ProgressFn progress, double rangeStart,
                              double rangeEnd) {
    DecodeResult res;
    if (count < 2) count = 2;
    if (count > 40) count = 40;

    ComPtr<IMFSourceReader> reader;
    if (!OpenReader(path, &reader)) {
        res.error = L"Could not open this video.";
        return res;
    }
    res.info.path = path;
    res.info.fileName = FileNameOf(path);
    res.info.duration = ReadDuration(reader.Get());

    {
        ComPtr<IMFMediaType> native;
        UINT32 w = 0, h = 0;
        if (SUCCEEDED(reader->GetNativeMediaType((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, &native))) {
            MFGetAttributeSize(native.Get(), MF_MT_FRAME_SIZE, &w, &h);
        }
        res.info.width = (int)w;
        res.info.height = (int)h;
    }

    if (!(res.info.duration > 0.0)) {
        res.error = L"This video has no readable duration.";
        return res;
    }

    ComPtr<IMFMediaType> rgbType;
    if (FAILED(MFCreateMediaType(&rgbType))) {
        res.error = L"Could not prepare the decoder.";
        return res;
    }
    rgbType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    rgbType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
    if (FAILED(reader->SetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, nullptr, rgbType.Get()))) {
        res.error = L"This video format is not supported by Windows Media Foundation.";
        return res;
    }

    int outW = 0, outH = 0;
    CurrentSize(reader.Get(), outW, outH);
    if (outW <= 0 || outH <= 0) {
        res.error = L"Could not determine the frame size.";
        return res;
    }
    res.info.width = outW;
    res.info.height = outH;

    double from = 0.0;
    double to = res.info.duration;
    if (rangeEnd > rangeStart) {
        from = std::max(0.0, std::min(rangeStart, res.info.duration));
        to = std::max(from, std::min(rangeEnd, res.info.duration));
        if (to - from < 0.02) {
            from = 0.0;
            to = res.info.duration;
        }
    }
    const LONGLONG from100 = (LONGLONG)llround(from * 1e7);
    const LONGLONG to100 = (LONGLONG)llround(to * 1e7);
    const LONGLONG span100 = to100 - from100;
    std::vector<Frame> frames;
    frames.reserve((size_t)count);

    for (int i = 0; i < count; i++) {
        if (progress && !progress(i, count)) {
            res.cancelled = true;
            FreeFrames(frames);
            return res;
        }

        const LONGLONG target = from100 + (LONGLONG)((double)span100 * ((double)i + 0.5) / (double)count);
        LONGLONG seekTo = target - 5000000LL;
        if (seekTo < from100) seekTo = from100;
        if (seekTo < 0) seekTo = 0;

        PROPVARIANT pos;
        PropVariantInit(&pos);
        pos.vt = VT_I8;
        pos.hVal.QuadPart = seekTo;
        reader->SetCurrentPosition(GUID_NULL, pos);
        PropVariantClear(&pos);

        ComPtr<IMFSample> prevSample;
        LONGLONG prevTs = 0;
        bool havePrev = false;
        ComPtr<IMFSample> chosen;
        LONGLONG chosenTs = target;

        for (int guard = 0; guard < 4000; guard++) {
            DWORD flags = 0;
            LONGLONG ts = 0;
            ComPtr<IMFSample> sample;
            HRESULT hr = reader->ReadSample((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, nullptr, &flags, &ts, &sample);
            if (FAILED(hr)) break;
            if (flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) {
                int nw = outW, nh = outH;
                CurrentSize(reader.Get(), nw, nh);
                if (nw != outW || nh != outH) {
                    outW = nw;
                    outH = nh;
                    havePrev = false;
                    prevSample.Reset();
                }
            }
            if (flags & MF_SOURCE_READERF_ENDOFSTREAM) break;
            if (!sample) continue;

            if (ts > target) {
                if (havePrev) {
                    chosen = prevSample;
                    chosenTs = prevTs;
                } else {
                    chosen = sample;
                    chosenTs = ts;
                }
                break;
            }
            prevSample = sample;
            prevTs = ts;
            havePrev = true;
        }
        if (!chosen && havePrev) {
            chosen = prevSample;
            chosenTs = prevTs;
        }
        if (!chosen) continue;

        Bitmap* raw = SampleToBitmap(chosen.Get(), outW, outH);
        if (!raw) continue;

        const int srcW = raw->GetWidth();
        const int srcH = raw->GetHeight();
        double scale = 1.0;
        const double maxW = 1280.0;
        const double maxPixels = 1280.0 * 720.0;
        if (srcW > maxW) scale = maxW / srcW;
        if ((double)srcW * srcH * scale * scale > maxPixels) scale = std::sqrt(maxPixels / ((double)srcW * srcH));

        Bitmap* finalBmp = raw;
        if (scale < 0.999) {
            int nw = std::max(1, (int)llround(srcW * scale));
            int nh = std::max(1, (int)llround(srcH * scale));
            finalBmp = ScaleBitmap(raw, nw, nh);
            delete raw;
        }
        Frame f;
        f.bitmap = finalBmp;
        f.time = (double)chosenTs / 1e7;
        if (f.time < 0) f.time = 0;
        frames.push_back(f);
    }

    if (frames.empty()) {
        res.error = L"No video frames could be decoded from this file.";
        return res;
    }

    if (progress) progress(count, count);
    res.ok = true;
    res.frames = std::move(frames);
    return res;
}

Bitmap* ScaleBitmap(Bitmap* src, int width, int height) {
    if (!src) return nullptr;
    if (width < 1) width = 1;
    if (height < 1) height = 1;
    Bitmap* dst = new Bitmap(width, height, PixelFormat32bppPARGB);
    Graphics g(dst);
    g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
    g.SetPixelOffsetMode(PixelOffsetModeHighQuality);
    g.SetCompositingMode(CompositingModeSourceCopy);
    g.DrawImage(src, Rect(0, 0, width, height), 0, 0, src->GetWidth(), src->GetHeight(), UnitPixel);
    return dst;
}

static void AddRoundRect(GraphicsPath& path, const RectF& r, float rad) {
    float d = rad * 2.0f;
    if (d > r.Width) d = r.Width;
    if (d > r.Height) d = r.Height;
    path.AddArc(r.X, r.Y, d, d, 180.0f, 90.0f);
    path.AddArc(r.X + r.Width - d, r.Y, d, d, 270.0f, 90.0f);
    path.AddArc(r.X + r.Width - d, r.Y + r.Height - d, d, d, 0.0f, 90.0f);
    path.AddArc(r.X, r.Y + r.Height - d, d, d, 90.0f, 90.0f);
    path.CloseFigure();
}

static void DrawLabel(Graphics& g, const std::wstring& text, const Font& font, const Color& color, const RectF& rect,
                      StringAlignment align, bool wrap = false, bool ellipsis = false) {
    StringFormat sf;
    sf.SetAlignment(align);
    sf.SetLineAlignment(StringAlignmentCenter);
    if (!wrap) sf.SetFormatFlags(StringFormatFlagsNoWrap);
    if (ellipsis) sf.SetTrimming(StringTrimmingEllipsisCharacter);
    SolidBrush brush(color);
    g.DrawString(text.c_str(), -1, &font, rect, &sf, &brush);
}

Bitmap* RenderSheet(const std::vector<Frame>& frames, const VideoInfo& info, const std::wstring& baseName,
                    const SheetOptions& opt, int& outCols, int& outRows) {
    const int n = (int)frames.size();
    if (n == 0) return nullptr;

    const bool light = opt.light;
    const bool showNum = opt.showNumbers;
    const bool showTime = opt.showTime;
    const bool showHeader = opt.showHeader;
    const int cellW = opt.cellWidth;
    double aspect = 9.0 / 16.0;
    if (info.width > 0 && info.height > 0) aspect = (double)info.height / (double)info.width;
    aspect = std::max(0.5, std::min(2.0, aspect));
    const int cellH = (int)llround(cellW * aspect);
    const int cols = opt.columns > 0 ? opt.columns : AutoColumns(n);
    const int rows = (n + cols - 1) / cols;
    outCols = cols;
    outRows = rows;

    const int pad = 22;
    const int gap = 14;
    const int labelH = (showNum || showTime) ? 38 : 0;
    const int titleH = showHeader ? 64 : 0;
    const int gridTop = showHeader ? titleH + 4 : pad;
    const int W = pad * 2 + cols * cellW + (cols - 1) * gap;
    const int H = gridTop + rows * (cellH + labelH) + (rows - 1) * gap + pad;

    Bitmap* sheet = new Bitmap(W, H, PixelFormat32bppPARGB);
    Graphics g(sheet);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
    g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
    g.SetPixelOffsetMode(PixelOffsetModeHighQuality);

    const Color bg = light ? Rgb(0xeef1f6) : Rgb(0x0c1017);
    const Color cardBg = light ? Rgb(0xffffff) : Rgb(0x1a2230);
    const Color cardBorder = light ? Rgb(0xd9e0ea) : Rgb(0x283246);
    const Color textCol = light ? Rgb(0x1b2430) : Rgb(0xe8eef7);
    const Color mutedCol = light ? Rgb(0x5d6b7e) : Rgb(0x94a3b8);
    const Color accent = Rgb(0x5aa9ff);
    const Color divider = light ? Rgb(0xd9e0ea) : Rgb(0x1c2534);

    SolidBrush bgBrush(bg);
    g.FillRectangle(&bgBrush, 0, 0, W, H);

    if (showHeader) {
        Font titleFont(L"Segoe UI", 17.0f, FontStyleBold, UnitPixel);
        DrawLabel(g, FormatString(L"Frame Sheet - %d frames", n), titleFont, textCol, RectF((REAL)pad, 6.0f, (REAL)(W - pad * 2), 38.0f),
                  StringAlignmentFar, false, true);

        std::wstring name = baseName;
        if (name.size() > 36) name = name.substr(0, 33) + L"...";
        std::wstring left = name + L"  |  " + FormatTime(info.duration);
        Font metaFont(L"Segoe UI", 13.0f, FontStyleBold, UnitPixel);
        DrawLabel(g, left, metaFont, mutedCol, RectF((REAL)pad, 6.0f, (REAL)(W - pad * 2 - 280), 38.0f), StringAlignmentNear, false, true);

        SolidBrush divBrush(divider);
        g.FillRectangle(&divBrush, pad, titleH - 8, W - pad * 2, 1);
    }

    Font badgeFont(L"Segoe UI", 12.0f, FontStyleBold, UnitPixel);
    Font timeFont(L"Consolas", 13.0f, FontStyleBold, UnitPixel);
    SolidBrush whiteBrush(Rgb(0xffffff));

    for (int i = 0; i < n; i++) {
        const Frame& fr = frames[i];
        if (!fr.bitmap) continue;
        const int r = i / cols;
        const int c = i % cols;
        const REAL x = (REAL)(pad + c * (cellW + gap));
        const REAL y = (REAL)(gridTop + r * (cellH + labelH + gap));
        const REAL cardH = (REAL)(cellH + labelH);

        GraphicsPath cardPath;
        AddRoundRect(cardPath, RectF(x, y, (REAL)cellW, cardH), 12.0f);
        SolidBrush cardBrush(cardBg);
        g.FillPath(&cardBrush, &cardPath);
        Pen borderPen(cardBorder, 1.0f);
        g.DrawPath(&borderPen, &cardPath);

        GraphicsPath imgClip;
        AddRoundRect(imgClip, RectF(x, y, (REAL)cellW, (REAL)cellH), 12.0f);
        const GraphicsState saved = g.Save();
        g.SetClip(&imgClip);
        SolidBrush blackBrush(Color(255, 0, 0, 0));
        g.FillRectangle(&blackBrush, x, y, (REAL)cellW, (REAL)cellH);

        Bitmap* src = fr.bitmap;
        const REAL sw = (REAL)src->GetWidth();
        const REAL sh = (REAL)src->GetHeight();
        if (opt.fill) {
            REAL sx = 0.0f, sy = 0.0f, cw = sw, ch = sh;
            const REAL srcAspect = sw / sh;
            const REAL cellAspect = (REAL)cellW / (REAL)cellH;
            if (srcAspect > cellAspect) {
                cw = sh * cellAspect;
                sx = (sw - cw) / 2.0f;
            } else {
                ch = sw / cellAspect;
                sy = (sh - ch) / 2.0f;
            }
            g.DrawImage(src, RectF(x, y, (REAL)cellW, (REAL)cellH), sx, sy, cw, ch, UnitPixel);
        } else {
            const REAL sc = std::min((REAL)cellW / sw, (REAL)cellH / sh);
            const REAL dw = sw * sc;
            const REAL dh = sh * sc;
            g.DrawImage(src, RectF(x + ((REAL)cellW - dw) / 2.0f, y + ((REAL)cellH - dh) / 2.0f, dw, dh));
        }
        g.Restore(saved);

        if (labelH > 0) {
            const REAL midY = y + (REAL)cellH + (REAL)labelH / 2.0f;
            if (showNum) {
                const REAL bx = x + (REAL)cellW - 14.0f - 12.0f;
                SolidBrush accentBrush(accent);
                g.FillEllipse(&accentBrush, bx - 12.0f, midY - 12.0f, 24.0f, 24.0f);
                DrawLabel(g, FormatString(L"%d", i + 1), badgeFont, Color(255, 255, 255, 255), RectF(bx - 12.0f, midY - 12.0f, 24.0f, 24.0f),
                          StringAlignmentCenter);
            }
            if (showTime) {
                DrawLabel(g, FormatTime(fr.time), timeFont, mutedCol, RectF(x + 14.0f, midY - 12.0f, 110.0f, 24.0f), StringAlignmentNear);
            }
        }
    }
    return sheet;
}

static bool GetEncoderClsid(const wchar_t* mime, CLSID* clsid) {
    UINT num = 0, size = 0;
    GetImageEncodersSize(&num, &size);
    if (size == 0) return false;
    std::vector<BYTE> buffer(size);
    ImageCodecInfo* info = (ImageCodecInfo*)buffer.data();
    GetImageEncoders(num, size, info);
    for (UINT i = 0; i < num; i++) {
        if (wcscmp(info[i].MimeType, mime) == 0) {
            *clsid = info[i].Clsid;
            return true;
        }
    }
    return false;
}

bool EncodeBitmap(Bitmap* bmp, ImageFormat format, std::vector<uint8_t>& out, ULONG jpegQuality) {
    out.clear();
    if (!bmp) return false;
    const wchar_t* mime = format == ImageFormat::Jpeg ? L"image/jpeg" : L"image/png";
    CLSID clsid;
    if (!GetEncoderClsid(mime, &clsid)) return false;

    ComPtr<IStream> stream;
    if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &stream))) return false;

    Status st;
    if (format == ImageFormat::Jpeg) {
        EncoderParameters params;
        params.Count = 1;
        params.Parameter[0].Guid = EncoderQuality;
        params.Parameter[0].Type = EncoderParameterValueTypeLong;
        params.Parameter[0].NumberOfValues = 1;
        params.Parameter[0].Value = &jpegQuality;
        st = bmp->Save(stream.Get(), &clsid, &params);
    } else {
        st = bmp->Save(stream.Get(), &clsid, nullptr);
    }
    if (st != Ok) return false;

    STATSTG stat;
    if (FAILED(stream->Stat(&stat, STATFLAG_NONAME))) return false;
    const size_t total = (size_t)stat.cbSize.QuadPart;
    out.resize(total);
    LARGE_INTEGER zero;
    zero.QuadPart = 0;
    stream->Seek(zero, STREAM_SEEK_SET, nullptr);
    ULONG read = 0;
    if (total > 0) stream->Read(out.data(), (ULONG)total, &read);
    return read == total;
}

bool WriteAllBytes(const std::wstring& path, const std::vector<uint8_t>& data) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    bool ok = true;
    size_t offset = 0;
    while (offset < data.size()) {
        DWORD chunk = (DWORD)std::min<size_t>(data.size() - offset, 1u << 24);
        if (!WriteFile(file, data.data() + offset, chunk, &written, nullptr) || written == 0) {
            ok = false;
            break;
        }
        offset += written;
    }
    CloseHandle(file);
    return ok;
}

static uint32_t Crc32(const uint8_t* data, size_t len) {
    static uint32_t table[256];
    static bool init = false;
    if (!init) {
        for (uint32_t n = 0; n < 256; n++) {
            uint32_t c = n;
            for (int k = 0; k < 8; k++) c = (c & 1) ? (0xedb88320u ^ (c >> 1)) : (c >> 1);
            table[n] = c;
        }
        init = true;
    }
    uint32_t c = 0xffffffffu;
    for (size_t i = 0; i < len; i++) c = table[(c ^ data[i]) & 0xff] ^ (c >> 8);
    return c ^ 0xffffffffu;
}

static void Put16(std::vector<uint8_t>& v, uint16_t x) {
    v.push_back((uint8_t)(x & 0xff));
    v.push_back((uint8_t)((x >> 8) & 0xff));
}

static void Put32(std::vector<uint8_t>& v, uint32_t x) {
    v.push_back((uint8_t)(x & 0xff));
    v.push_back((uint8_t)((x >> 8) & 0xff));
    v.push_back((uint8_t)((x >> 16) & 0xff));
    v.push_back((uint8_t)((x >> 24) & 0xff));
}

bool BuildZip(const std::vector<std::pair<std::wstring, std::vector<uint8_t>>>& files, std::vector<uint8_t>& out) {
    out.clear();
    struct Entry {
        std::string name;
        uint32_t crc;
        uint32_t size;
        uint32_t offset;
    };
    std::vector<Entry> entries;
    entries.reserve(files.size());

    for (const auto& f : files) {
        Entry e;
        int need = WideCharToMultiByte(CP_UTF8, 0, f.first.c_str(), (int)f.first.size(), nullptr, 0, nullptr, nullptr);
        e.name.resize((size_t)need);
        WideCharToMultiByte(CP_UTF8, 0, f.first.c_str(), (int)f.first.size(), e.name.data(), need, nullptr, nullptr);
        e.crc = Crc32(f.second.data(), f.second.size());
        e.size = (uint32_t)f.second.size();
        e.offset = (uint32_t)out.size();

        Put32(out, 0x04034b50u);
        Put16(out, 20);
        Put16(out, 0x0800);
        Put16(out, 0);
        Put16(out, 0);
        Put16(out, 0x21);
        Put32(out, e.crc);
        Put32(out, e.size);
        Put32(out, e.size);
        Put16(out, (uint16_t)e.name.size());
        Put16(out, 0);
        out.insert(out.end(), e.name.begin(), e.name.end());
        out.insert(out.end(), f.second.begin(), f.second.end());
        entries.push_back(e);
    }

    const size_t centralStart = out.size();
    for (const Entry& e : entries) {
        Put32(out, 0x02014b50u);
        Put16(out, 20);
        Put16(out, 20);
        Put16(out, 0x0800);
        Put16(out, 0);
        Put16(out, 0);
        Put16(out, 0x21);
        Put32(out, e.crc);
        Put32(out, e.size);
        Put32(out, e.size);
        Put16(out, (uint16_t)e.name.size());
        Put16(out, 0);
        Put16(out, 0);
        Put16(out, 0);
        Put16(out, 0);
        Put32(out, 0);
        Put32(out, e.offset);
        out.insert(out.end(), e.name.begin(), e.name.end());
    }
    const size_t centralSize = out.size() - centralStart;

    Put32(out, 0x06054b50u);
    Put16(out, 0);
    Put16(out, 0);
    Put16(out, (uint16_t)entries.size());
    Put16(out, (uint16_t)entries.size());
    Put32(out, (uint32_t)centralSize);
    Put32(out, (uint32_t)centralStart);
    Put16(out, 0);
    return true;
}

}
