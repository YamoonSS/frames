#include <windows.h>
#include <windowsx.h>
#include <commdlg.h>
#include <gdiplus.h>
#include <mfapi.h>
#include <shellapi.h>
#include <shlwapi.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cwctype>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "media.h"

#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "gdiplus.lib")
#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "shlwapi.lib")
#pragma comment(linker, "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

using namespace Gdiplus;
using namespace fr;

namespace {

constexpr UINT WM_APP_PROGRESS = WM_APP + 1;
constexpr UINT WM_APP_DONE = WM_APP + 2;
constexpr int kWidths[4] = {200, 280, 360, 480};
constexpr int kColsCount = 6;

enum class Hit : int {
    None = -1,
    Open, Extract, Cancel, SaveSheet, ExportZip,
    FramesPrev, FramesNext, ColsPrev, ColsNext, WidthPrev, WidthNext, FormatPrev, FormatNext,
    ToggleNumbers, ToggleTime, ToggleLight,
    Count
};

struct Control {
    RectF rect;
    bool enabled = false;
};

struct App {
    HWND hwnd = nullptr;
    float scale = 1.0f;
    int cw = 0;
    int ch = 0;
    std::wstring pendingOpen;

    VideoInfo info;
    bool hasVideo = false;
    uint64_t fileSize = 0;

    int frameCount = 12;
    int colsIndex = 0;
    int widthIndex = 2;
    int formatIndex = 0;
    bool showNumbers = true;
    bool showTime = true;
    bool light = false;

    std::vector<Frame> frames;
    Bitmap* sheet = nullptr;
    Bitmap* preview = nullptr;
    int previewW = 0;
    int previewH = 0;
    int sheetCols = 0;
    int sheetRows = 0;
    std::wstring hint;

    std::atomic<bool> busy{false};
    std::atomic<bool> cancelFlag{false};
    std::thread worker;
    int progressDone = 0;
    int progressTotal = 1;
    std::wstring progressLabel;

    std::wstring status;
    bool statusError = false;

    Hit hover = Hit::None;
    Hit pressed = Hit::None;
    bool tracking = false;

    std::array<Control, (int)Hit::Count> ctrl;

    RectF panelL, panelR, logoRect, fileRect, progressRect, statusRect, stageRect, hintRect, previewTitleRect;

    Control& C(Hit h) { return ctrl[(int)h]; }
};

App g;

Color Rgb(uint32_t hex, BYTE alpha = 255) {
    return Color(alpha, (BYTE)((hex >> 16) & 0xff), (BYTE)((hex >> 8) & 0xff), (BYTE)(hex & 0xff));
}

float S(float v) {
    return v * g.scale;
}

Font MakeFont(float px, int style = FontStyleRegular, const WCHAR* family = L"Segoe UI") {
    return Font(family, px, style, UnitPixel);
}

void UiText(Graphics& gfx, const std::wstring& text, Font& font, const Color& color, const RectF& rect,
            StringAlignment align, StringAlignment lineAlign = StringAlignmentCenter, bool wrap = false, bool ellipsis = false) {
    if (text.empty()) return;
    StringFormat sf;
    sf.SetAlignment(align);
    sf.SetLineAlignment(lineAlign);
    if (!wrap) sf.SetFormatFlags(StringFormatFlagsNoWrap);
    if (ellipsis) sf.SetTrimming(StringTrimmingEllipsisCharacter);
    SolidBrush brush(color);
    gfx.DrawString(text.c_str(), -1, &font, rect, &sf, &brush);
}

void MakeRound(GraphicsPath& path, const RectF& r, float radius) {
    const float d = std::min(radius * 2.0f, std::min(r.Width, r.Height));
    path.AddArc(r.X, r.Y, d, d, 180.0f, 90.0f);
    path.AddArc(r.X + r.Width - d, r.Y, d, d, 270.0f, 90.0f);
    path.AddArc(r.X + r.Width - d, r.Y + r.Height - d, d, d, 0.0f, 90.0f);
    path.AddArc(r.X, r.Y + r.Height - d, d, d, 90.0f, 90.0f);
    path.CloseFigure();
}

void FillRound(Graphics& gfx, const RectF& r, float radius, const Color& color) {
    GraphicsPath path;
    MakeRound(path, r, radius);
    SolidBrush brush(color);
    gfx.FillPath(&brush, &path);
}

void StrokeRound(Graphics& gfx, const RectF& r, float radius, const Color& color, float width = 1.0f) {
    GraphicsPath path;
    MakeRound(path, r, radius);
    Pen pen(color, width);
    gfx.DrawPath(&pen, &path);
}

void FillRoundGradient(Graphics& gfx, const RectF& r, float radius, uint32_t c1, uint32_t c2) {
    GraphicsPath path;
    MakeRound(path, r, radius);
    LinearGradientBrush brush(PointF(r.X, r.Y), PointF(r.X + r.Width, r.Y + r.Height), Rgb(c1), Rgb(c2));
    brush.SetWrapMode(WrapModeTileFlipXY);
    gfx.FillPath(&brush, &path);
}

void Glow(Graphics& gfx, float cx, float cy, float rx, float ry, const Color& center, const Color& edge) {
    GraphicsPath path;
    path.AddEllipse(cx - rx, cy - ry, rx * 2.0f, ry * 2.0f);
    PathGradientBrush pgb(&path);
    pgb.SetCenterPoint(PointF(cx, cy));
    pgb.SetCenterColor(center);
    Color surround[] = {edge};
    int count = 1;
    pgb.SetSurroundColors(surround, &count);
    gfx.FillPath(&pgb, &path);
}

std::wstring FilterString(const std::vector<std::pair<std::wstring, std::wstring>>& items) {
    std::wstring f;
    for (const auto& it : items) {
        f += it.first;
        f.push_back(L'\0');
        f += it.second;
        f.push_back(L'\0');
    }
    f.push_back(L'\0');
    return f;
}

bool OpenVideoDialog(HWND hwnd, std::wstring& out) {
    std::wstring filter = FilterString({
        {L"Video files", L"*.mp4;*.mov;*.m4v;*.wmv;*.avi;*.mkv;*.webm;*.ts;*.mts;*.3gp;*.mpg;*.mpeg"},
        {L"All files", L"*.*"},
    });
    wchar_t file[4096] = L"";
    OPENFILENAMEW ofn;
    ZeroMemory(&ofn, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd;
    ofn.lpstrFilter = filter.c_str();
    ofn.nFilterIndex = 1;
    ofn.lpstrFile = file;
    ofn.nMaxFile = _countof(file);
    ofn.lpstrTitle = L"Open video";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&ofn)) return false;
    out = file;
    return true;
}

bool SaveFileDialog(HWND hwnd, const std::wstring& title, const std::vector<std::pair<std::wstring, std::wstring>>& filters,
                    const std::wstring& defExt, int defIndex, const std::wstring& defName, std::wstring& out) {
    std::wstring filter = FilterString(filters);
    wchar_t file[4096] = L"";
    wcsncpy_s(file, defName.c_str(), _TRUNCATE);
    OPENFILENAMEW ofn;
    ZeroMemory(&ofn, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd;
    ofn.lpstrFilter = filter.c_str();
    ofn.nFilterIndex = (DWORD)defIndex;
    ofn.lpstrFile = file;
    ofn.nMaxFile = _countof(file);
    ofn.lpstrTitle = title.c_str();
    ofn.lpstrDefExt = defExt.c_str();
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetSaveFileNameW(&ofn)) return false;
    out = file;
    return true;
}

void ClearResult() {
    FreeFrames(g.frames);
    delete g.sheet;
    g.sheet = nullptr;
    delete g.preview;
    g.preview = nullptr;
    g.previewW = 0;
    g.previewH = 0;
    g.sheetCols = 0;
    g.sheetRows = 0;
    g.hint.clear();
}

void UpdatePreview() {
    if (!g.sheet) return;
    const float availW = g.stageRect.Width - S(28);
    const float availH = g.stageRect.Height - S(28);
    if (availW < 40.0f || availH < 40.0f) return;
    const int sw = (int)g.sheet->GetWidth();
    const int sh = (int)g.sheet->GetHeight();
    double sc = std::min((double)availW / sw, (double)availH / sh);
    if (sc > 1.0) sc = 1.0;
    const int pw = std::max(1, (int)llround(sw * sc));
    const int ph = std::max(1, (int)llround(sh * sc));
    if (g.preview && (g.previewW != pw || g.previewH != ph)) {
        delete g.preview;
        g.preview = nullptr;
    }
    if (!g.preview) {
        g.preview = ScaleBitmap(g.sheet, pw, ph);
        g.previewW = pw;
        g.previewH = ph;
    }
}

void RebuildSheet() {
    delete g.sheet;
    g.sheet = nullptr;
    delete g.preview;
    g.preview = nullptr;
    g.previewW = 0;
    g.previewH = 0;
    if (g.frames.empty()) {
        g.hint.clear();
        return;
    }
    SheetOptions opt;
    opt.columns = g.colsIndex == 0 ? 0 : g.colsIndex + 1;
    opt.cellWidth = kWidths[g.widthIndex];
    opt.showNumbers = g.showNumbers;
    opt.showTime = g.showTime;
    opt.light = g.light;
    opt.format = g.formatIndex == 1 ? ImageFormat::Jpeg : ImageFormat::Png;
    g.sheet = RenderSheet(g.frames, g.info, BaseName(g.info.path), opt, g.sheetCols, g.sheetRows);
    if (g.sheet) {
        g.hint = FormatString(L"%d frames  |  grid %dx%d  |  %dx%d px", (int)g.frames.size(), g.sheetCols, g.sheetRows,
                              (int)g.sheet->GetWidth(), (int)g.sheet->GetHeight());
    }
    UpdatePreview();
}

void LoadVideoFile(const std::wstring& path) {
    VideoInfo info;
    if (!ProbeVideo(path, info) || !(info.duration > 0.0)) {
        g.status = L"Could not open this video. Try an MP4 (H.264), MOV or WMV file.";
        g.statusError = true;
        InvalidateRect(g.hwnd, nullptr, FALSE);
        return;
    }
    ClearResult();
    g.info = info;
    g.hasVideo = true;
    WIN32_FILE_ATTRIBUTE_DATA fad;
    g.fileSize = 0;
    if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad)) {
        g.fileSize = ((uint64_t)fad.nFileSizeHigh << 32) | (uint64_t)fad.nFileSizeLow;
    }
    g.status.clear();
    g.statusError = false;
    InvalidateRect(g.hwnd, nullptr, FALSE);
}

void StartExtract() {
    if (!g.hasVideo || g.busy.load()) return;
    g.busy = true;
    g.cancelFlag = false;
    g.progressDone = 0;
    g.progressTotal = g.frameCount;
    g.progressLabel = L"Preparing video...";
    g.status.clear();
    g.statusError = false;
    if (g.worker.joinable()) g.worker.join();
    HWND hwnd = g.hwnd;
    std::wstring path = g.info.path;
    int count = g.frameCount;
    g.worker = std::thread([hwnd, path, count]() {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        auto* result = new DecodeResult();
        *result = DecodeVideoFrames(path, count, [hwnd](int done, int total) -> bool {
            if (g.cancelFlag.load()) return false;
            PostMessageW(hwnd, WM_APP_PROGRESS, (WPARAM)done, (LPARAM)total);
            return !g.cancelFlag.load();
        });
        PostMessageW(hwnd, WM_APP_DONE, 0, (LPARAM)result);
        CoUninitialize();
    });
    InvalidateRect(hwnd, nullptr, FALSE);
}

void FinishExtract(DecodeResult* raw) {
    if (g.worker.joinable()) g.worker.join();
    g.busy = false;
    std::unique_ptr<DecodeResult> holder(raw);
    DecodeResult* r = holder.get();
    if (r->ok) {
        ClearResult();
        g.frames = std::move(r->frames);
        g.info = r->info;
        g.status = FormatString(L"Extracted %d frames.", (int)g.frames.size());
        g.statusError = false;
        RebuildSheet();
    } else if (r->cancelled) {
        g.status = L"Extraction cancelled.";
        g.statusError = false;
    } else {
        g.status = r->error.empty() ? L"Could not extract frames from this video." : r->error;
        g.statusError = true;
    }
    InvalidateRect(g.hwnd, nullptr, FALSE);
}

void SaveSheetDialog() {
    if (!g.sheet || g.busy.load()) return;
    const bool jpeg = g.formatIndex == 1;
    std::wstring def = BaseName(g.info.path) + FormatString(L"_frames-%d.%s", (int)g.frames.size(), jpeg ? L"jpg" : L"png");
    std::wstring path;
    std::vector<std::pair<std::wstring, std::wstring>> filters = {{L"PNG image", L"*.png"}, {L"JPEG image", L"*.jpg;*.jpeg"}};
    if (!SaveFileDialog(g.hwnd, L"Save frame sheet", filters, jpeg ? L"jpg" : L"png", jpeg ? 2 : 1, def, path)) return;

    wchar_t extBuf[16] = L"";
    const wchar_t* extRaw = PathFindExtensionW(path.c_str());
    if (extRaw) wcsncpy_s(extBuf, extRaw, _TRUNCATE);
    for (wchar_t* p = extBuf; *p; ++p) *p = (wchar_t)towlower(*p);
    const std::wstring ext = extBuf;
    const ImageFormat fmt = (ext == L".jpg" || ext == L".jpeg") ? ImageFormat::Jpeg : ImageFormat::Png;

    std::vector<uint8_t> bytes;
    if (!EncodeBitmap(g.sheet, fmt, bytes, 92) || !WriteAllBytes(path, bytes)) {
        g.status = L"Could not save the sheet. Check the folder and try again.";
        g.statusError = true;
    } else {
        g.status = FormatString(L"Saved %s (%s).", FileNameOf(path).c_str(), FormatBytes(bytes.size()).c_str());
        g.statusError = false;
    }
    InvalidateRect(g.hwnd, nullptr, FALSE);
}

void ExportZipDialog() {
    if (g.frames.empty() || g.busy.load()) return;
    std::wstring def = BaseName(g.info.path) + L"_frames.zip";
    std::wstring path;
    if (!SaveFileDialog(g.hwnd, L"Export frames as ZIP", {{L"ZIP archive", L"*.zip"}}, L"zip", 1, def, path)) return;

    g.status = L"Packing frames...";
    g.statusError = false;
    InvalidateRect(g.hwnd, nullptr, FALSE);
    UpdateWindow(g.hwnd);

    const ImageFormat fmt = g.formatIndex == 1 ? ImageFormat::Jpeg : ImageFormat::Png;
    const wchar_t* ext = fmt == ImageFormat::Jpeg ? L"jpg" : L"png";
    std::vector<std::pair<std::wstring, std::vector<uint8_t>>> files;
    files.reserve(g.frames.size());
    bool ok = true;
    for (size_t i = 0; i < g.frames.size(); i++) {
        std::vector<uint8_t> bytes;
        if (!EncodeBitmap(g.frames[i].bitmap, fmt, bytes, 92)) {
            ok = false;
            break;
        }
        files.emplace_back(FormatString(L"frame-%02d.%s", (int)i + 1, ext), std::move(bytes));
    }
    std::vector<uint8_t> zip;
    if (ok) ok = BuildZip(files, zip) && WriteAllBytes(path, zip);
    if (!ok) {
        g.status = L"Could not write the ZIP file. Check the folder and try again.";
        g.statusError = true;
    } else {
        g.status = FormatString(L"Exported %d frames to %s (%s).", (int)files.size(), FileNameOf(path).c_str(), FormatBytes(zip.size()).c_str());
        g.statusError = false;
    }
    InvalidateRect(g.hwnd, nullptr, FALSE);
}

void ComputeLayout() {
    const float W = (float)g.cw;
    const float H = (float)g.ch;
    const float margin = S(26);
    const float headerTop = S(22);
    const float headerH = S(66);
    const float top = headerTop + headerH + S(10);
    const float bottom = H - margin;

    g.panelL = RectF(margin, top, S(344), std::max(S(200.0f), bottom - top));
    const float rx = margin + S(344) + S(20);
    g.panelR = RectF(rx, top, std::max(S(200.0f), W - rx - margin), std::max(S(200.0f), bottom - top));
    g.logoRect = RectF(margin, headerTop + S(8), S(46), S(46));

    for (Control& c : g.ctrl) {
        c.enabled = false;
        c.rect = RectF(0, 0, 0, 0);
    }

    const bool idle = !g.busy.load();
    const bool canExtract = g.hasVideo && idle;
    const bool canSave = g.sheet != nullptr && idle;
    const bool canZip = !g.frames.empty() && idle;

    const float px = g.panelL.X + S(20);
    const float pw = g.panelL.Width - S(40);
    float y = g.panelL.Y + S(20);

    auto set = [&](Hit h, const RectF& r, bool en) {
        g.C(h).rect = r;
        g.C(h).enabled = en;
    };

    set(Hit::Open, RectF(px, y, pw, S(46)), idle);
    y += S(46) + S(12);
    g.fileRect = RectF(px, y, pw, S(48));
    y += S(48) + S(10);

    const float rowH = S(38);
    auto row = [&](Hit prev, Hit next, bool prevEn, bool nextEn) {
        const float bx = px + pw - S(128);
        const float by = y + (rowH - S(30)) / 2.0f;
        set(prev, RectF(bx, by, S(34), S(30)), prevEn);
        set(next, RectF(bx + S(128) - S(34), by, S(34), S(30)), nextEn);
        y += rowH;
    };
    row(Hit::FramesPrev, Hit::FramesNext, canExtract && g.frameCount > 2, canExtract && g.frameCount < 40);
    row(Hit::ColsPrev, Hit::ColsNext, canExtract && g.colsIndex > 0, canExtract && g.colsIndex < kColsCount - 1);
    row(Hit::WidthPrev, Hit::WidthNext, canExtract && g.widthIndex > 0, canExtract && g.widthIndex < 3);
    row(Hit::FormatPrev, Hit::FormatNext, canExtract && g.formatIndex > 0, canExtract && g.formatIndex < 1);
    y += S(6);

    auto toggle = [&](Hit h) {
        set(h, RectF(px, y, pw, S(34)), canExtract);
        y += S(34);
    };
    toggle(Hit::ToggleNumbers);
    toggle(Hit::ToggleTime);
    toggle(Hit::ToggleLight);
    y += S(8);

    set(Hit::Extract, RectF(px, y, pw, S(46)), canExtract);
    y += S(46) + S(8);
    if (g.busy.load()) {
        set(Hit::Cancel, RectF(px, y, pw, S(38)), true);
        y += S(38) + S(8);
    }
    set(Hit::SaveSheet, RectF(px, y, pw, S(40)), canSave);
    y += S(40) + S(8);
    set(Hit::ExportZip, RectF(px, y, pw, S(40)), canZip);
    y += S(40) + S(12);
    g.progressRect = RectF(px, y, pw, S(44));
    y += S(44) + S(6);
    g.statusRect = RectF(px, y, pw, std::max(S(20.0f), g.panelL.Y + g.panelL.Height - S(18) - y));

    g.previewTitleRect = RectF(g.panelR.X + S(20), g.panelR.Y + S(18), g.panelR.Width - S(40), S(24));
    const float sy = g.previewTitleRect.Y + S(24) + S(12);
    const float hintH = S(26);
    g.hintRect = RectF(g.panelR.X + S(20), g.panelR.Y + g.panelR.Height - S(16) - hintH, g.panelR.Width - S(40), hintH);
    g.stageRect = RectF(g.panelR.X + S(20), sy, g.panelR.Width - S(40), std::max(S(60.0f), g.hintRect.Y - S(6) - sy));
}

enum class BtnKind { Primary, Ghost, Danger };

void Overlay(Graphics& gfx, const RectF& r, float rad, BYTE alpha, bool white) {
    GraphicsPath path;
    MakeRound(path, r, rad);
    SolidBrush b(white ? Color(alpha, 255, 255, 255) : Color(alpha, 0, 0, 0));
    gfx.FillPath(&b, &path);
}

void DrawButton(Graphics& gfx, const RectF& r, const std::wstring& label, BtnKind kind, bool enabled, bool hover, bool pressed) {
    const float rad = S(12);
    if (kind == BtnKind::Primary) {
        Font f = MakeFont(S(14.5f), FontStyleBold);
        if (enabled) {
            FillRoundGradient(gfx, r, rad, 0x5aa9ff, 0x7c5cff);
            if (hover) Overlay(gfx, r, rad, 24, true);
            if (pressed) Overlay(gfx, r, rad, 45, false);
            UiText(gfx, label, f, Rgb(0xffffff), r, StringAlignmentCenter);
        } else {
            FillRound(gfx, r, rad, Rgb(0x1a2130));
            StrokeRound(gfx, r, rad, Rgb(0x232c3c));
            UiText(gfx, label, f, Rgb(0x58657a), r, StringAlignmentCenter);
        }
    } else if (kind == BtnKind::Ghost) {
        const Color fill = enabled ? (pressed ? Rgb(0x11161f) : (hover ? Rgb(0x1c232f) : Rgb(0x171d27))) : Rgb(0x12161e);
        const Color border = enabled ? (hover ? Rgb(0x3b4a63) : Rgb(0x2a3344)) : Rgb(0x1d2430);
        const Color text = enabled ? Rgb(0xe8ecf2) : Rgb(0x4c586c);
        FillRound(gfx, r, rad, fill);
        StrokeRound(gfx, r, rad, border);
        Font f = MakeFont(S(13.5f), FontStyleBold);
        UiText(gfx, label, f, text, r, StringAlignmentCenter);
    } else {
        Color fill = Rgb(0x2a1d22);
        if (hover) fill = Rgb(0x35232a);
        if (pressed) fill = Rgb(0x24181c);
        FillRound(gfx, r, rad, fill);
        StrokeRound(gfx, r, rad, Rgb(0x5c3038));
        Font f = MakeFont(S(13.5f), FontStyleBold);
        UiText(gfx, label, f, Rgb(0xff9a9a), r, StringAlignmentCenter);
    }
}

void DrawChevron(Graphics& gfx, float cx, float cy, float size, bool left, const Color& color) {
    Pen pen(color, S(1.8f));
    pen.SetStartCap(LineCapRound);
    pen.SetEndCap(LineCapRound);
    const float half = size * 0.5f;
    PointF pts[3];
    if (left) {
        pts[0] = PointF(cx + half, cy - size);
        pts[1] = PointF(cx - half, cy);
        pts[2] = PointF(cx + half, cy + size);
    } else {
        pts[0] = PointF(cx - half, cy - size);
        pts[1] = PointF(cx + half, cy);
        pts[2] = PointF(cx - half, cy + size);
    }
    gfx.DrawLines(&pen, pts, 3);
}

void DrawStepperRow(Graphics& gfx, const RectF& row, const std::wstring& label, const std::wstring& value, bool rowEnabled,
                    Hit prev, Hit next) {
    Font lf = MakeFont(S(13.0f));
    UiText(gfx, label, lf, rowEnabled ? Rgb(0x93a0b4) : Rgb(0x5c687d),
           RectF(row.X, row.Y, row.Width - S(138), row.Height), StringAlignmentNear);
    const RectF box(row.X + row.Width - S(128), row.Y + (row.Height - S(30)) / 2.0f, S(128), S(30));
    FillRound(gfx, box, S(9), Rgb(0x0d1118));
    StrokeRound(gfx, box, S(9), Rgb(0x283246));

    const RectF pr = g.C(prev).rect;
    const RectF nr = g.C(next).rect;
    Color cP = rowEnabled ? Rgb(0xe8ecf2) : Rgb(0x3e4a5e);
    Color cN = cP;
    if (rowEnabled && g.hover == prev) cP = Rgb(0x5aa9ff);
    if (rowEnabled && g.hover == next) cN = Rgb(0x5aa9ff);
    DrawChevron(gfx, pr.X + pr.Width / 2.0f, pr.Y + pr.Height / 2.0f, S(4.2f), true, cP);
    DrawChevron(gfx, nr.X + nr.Width / 2.0f, nr.Y + nr.Height / 2.0f, S(4.2f), false, cN);

    Font vf = MakeFont(S(13.5f), FontStyleBold);
    UiText(gfx, value, vf, rowEnabled ? Rgb(0xe8ecf2) : Rgb(0x5c687d), box, StringAlignmentCenter);
}

void DrawToggleRow(Graphics& gfx, const RectF& row, const std::wstring& label, bool on, bool enabled, bool hover) {
    Font lf = MakeFont(S(13.0f));
    UiText(gfx, label, lf, enabled ? Rgb(0xe1e7ef) : Rgb(0x5c687d),
           RectF(row.X, row.Y, row.Width - S(62), row.Height), StringAlignmentNear);
    const RectF sw(row.X + row.Width - S(42), row.Y + (row.Height - S(24)) / 2.0f, S(42), S(24));
    Color track = on ? Rgb(0x5aa9ff) : Rgb(0x2a3344);
    if (!enabled) track = on ? Rgb(0x2c4a6e) : Rgb(0x1f2733);
    FillRound(gfx, sw, S(12), track);
    if (enabled && hover) {
        StrokeRound(gfx, RectF(sw.X - S(3), sw.Y - S(3), sw.Width + S(6), sw.Height + S(6)), S(14), Color(110, 90, 169, 255));
    }
    const float kr = S(9);
    const float kx = on ? sw.X + sw.Width - S(3) - kr : sw.X + S(3) + kr;
    SolidBrush knob(on ? Color(255, 255, 255, 255) : (enabled ? Rgb(0xcfd8e6) : Rgb(0x7a8598)));
    gfx.FillEllipse(&knob, kx - kr, sw.Y + S(12) - kr, kr * 2.0f, kr * 2.0f);
}

void DrawUI(Graphics& gfx, int W, int H) {
    LinearGradientBrush bg(PointF(W * 0.15f, 0.0f), PointF(W * 0.85f, (REAL)H), Rgb(0x121826), Rgb(0x090b10));
    bg.SetWrapMode(WrapModeTileFlipXY);
    gfx.FillRectangle(&bg, 0, 0, W, H);

    Glow(gfx, W * 0.9f, -S(30), S(560), S(320), Color(50, 124, 92, 255), Color(0, 124, 92, 255));
    Glow(gfx, W * 0.02f, -S(20), S(480), S(280), Color(38, 90, 169, 255), Color(0, 90, 169, 255));

    FillRoundGradient(gfx, g.logoRect, S(14), 0x5aa9ff, 0x7c5cff);
    {
        const float cx = g.logoRect.X + g.logoRect.Width / 2.0f;
        const float cy = g.logoRect.Y + g.logoRect.Height / 2.0f;
        const float cell = S(10);
        const float gap = S(4);
        const float sx = cx - (cell * 2 + gap) / 2.0f;
        const float sy = cy - (cell * 2 + gap) / 2.0f;
        for (int r = 0; r < 2; r++) {
            for (int c = 0; c < 2; c++) {
                FillRound(gfx, RectF(sx + c * (cell + gap), sy + r * (cell + gap), cell, cell), S(3),
                          Color((r == 0 && c == 1) ? 200 : 240, 255, 255, 255));
            }
        }
    }

    const float tx = g.logoRect.X + g.logoRect.Width + S(14);
    {
        Font titleFont = MakeFont(S(24.0f), FontStyleBold);
        UiText(gfx, L"Frames", titleFont, Rgb(0xf2f5fa), RectF(tx, g.logoRect.Y - S(3), S(300), S(30)), StringAlignmentNear);
        Font subFont = MakeFont(S(12.8f));
        UiText(gfx, L"Turn a video into a numbered frame sheet. Everything stays on this PC.", subFont, Rgb(0x93a0b4),
               RectF(tx, g.logoRect.Y + S(26), S(620), S(22)), StringAlignmentNear, StringAlignmentCenter, false, true);
    }

    {
        Font pf = MakeFont(S(12.0f), FontStyleBold);
        const std::wstring pillText = L"Runs locally  -  no uploads";
        StringFormat mf;
        mf.SetFormatFlags(StringFormatFlagsNoWrap);
        RectF box;
        gfx.MeasureString(pillText.c_str(), -1, &pf, PointF(0.0f, 0.0f), &mf, &box);
        const float pw = box.Width + S(30);
        const float ph = S(30);
        RectF pill(g.panelR.X + g.panelR.Width - pw, g.logoRect.Y + S(8), pw, ph);
        FillRound(gfx, pill, ph / 2.0f, Color(150, 20, 25, 34));
        StrokeRound(gfx, pill, ph / 2.0f, Rgb(0x2b3547));
        UiText(gfx, pillText, pf, Rgb(0xa4b1c4), pill, StringAlignmentCenter);
    }

    FillRoundGradient(gfx, g.panelL, S(16), 0x181e29, 0x10141b);
    StrokeRound(gfx, g.panelL, S(16), Rgb(0x232a36));
    FillRoundGradient(gfx, g.panelR, S(16), 0x181e29, 0x10141b);
    StrokeRound(gfx, g.panelR, S(16), Rgb(0x232a36));

    const bool idle = !g.busy.load();
    const bool rowsEnabled = g.hasVideo && idle;

    DrawButton(gfx, g.C(Hit::Open).rect, L"Open video", BtnKind::Primary, g.C(Hit::Open).enabled, g.hover == Hit::Open,
               g.pressed == Hit::Open);

    {
        const RectF fr = g.fileRect;
        FillRound(gfx, fr, S(10), Rgb(0x0c1017));
        StrokeRound(gfx, fr, S(10), Rgb(0x1f2734));
        if (g.hasVideo) {
            Font nf = MakeFont(S(13.2f), FontStyleBold);
            UiText(gfx, g.info.fileName, nf, Rgb(0xe8ecf2), RectF(fr.X + S(12), fr.Y + S(6), fr.Width - S(24), S(20)),
                   StringAlignmentNear, StringAlignmentCenter, false, true);
            Font mf = MakeFont(S(12.0f));
            const std::wstring meta = FormatString(L"%dx%d  -  %s  -  %s", g.info.width, g.info.height,
                                                   FormatTime(g.info.duration).c_str(), FormatBytes(g.fileSize).c_str());
            UiText(gfx, meta, mf, Rgb(0x93a0b4), RectF(fr.X + S(12), fr.Y + S(25), fr.Width - S(24), S(18)),
                   StringAlignmentNear, StringAlignmentCenter, false, true);
        } else {
            Font mf = MakeFont(S(12.5f));
            UiText(gfx, L"No video loaded", mf, Rgb(0x6c788c), fr, StringAlignmentCenter);
        }
    }

    float y = g.fileRect.Y + g.fileRect.Height + S(10);
    const float px = g.panelL.X + S(20);
    const float pw = g.panelL.Width - S(40);
    const float rowH = S(38);
    auto rowRect = [&]() {
        RectF r(px, y, pw, rowH);
        y += rowH;
        return r;
    };

    DrawStepperRow(gfx, rowRect(), L"Frames", std::to_wstring(g.frameCount), rowsEnabled, Hit::FramesPrev, Hit::FramesNext);
    DrawStepperRow(gfx, rowRect(), L"Columns", g.colsIndex == 0 ? L"Auto" : std::to_wstring(g.colsIndex + 1), rowsEnabled,
                   Hit::ColsPrev, Hit::ColsNext);
    DrawStepperRow(gfx, rowRect(), L"Frame width", FormatString(L"%d px", kWidths[g.widthIndex]), rowsEnabled, Hit::WidthPrev,
                   Hit::WidthNext);
    DrawStepperRow(gfx, rowRect(), L"Image format", g.formatIndex == 1 ? L"JPEG" : L"PNG", rowsEnabled, Hit::FormatPrev,
                   Hit::FormatNext);
    y += S(6);

    DrawToggleRow(gfx, g.C(Hit::ToggleNumbers).rect, L"Show frame numbers", g.showNumbers, rowsEnabled, g.hover == Hit::ToggleNumbers);
    DrawToggleRow(gfx, g.C(Hit::ToggleTime).rect, L"Show timestamps", g.showTime, rowsEnabled, g.hover == Hit::ToggleTime);
    DrawToggleRow(gfx, g.C(Hit::ToggleLight).rect, L"Light sheet background", g.light, rowsEnabled, g.hover == Hit::ToggleLight);

    DrawButton(gfx, g.C(Hit::Extract).rect, g.busy.load() ? L"Extracting..." : L"Extract frames", BtnKind::Primary,
               g.C(Hit::Extract).enabled, g.hover == Hit::Extract, g.pressed == Hit::Extract);
    if (g.busy.load()) {
        DrawButton(gfx, g.C(Hit::Cancel).rect, L"Cancel", BtnKind::Danger, true, g.hover == Hit::Cancel, g.pressed == Hit::Cancel);
    }
    DrawButton(gfx, g.C(Hit::SaveSheet).rect, L"Save sheet", BtnKind::Ghost, g.C(Hit::SaveSheet).enabled, g.hover == Hit::SaveSheet,
               g.pressed == Hit::SaveSheet);
    DrawButton(gfx, g.C(Hit::ExportZip).rect, L"Export frames as ZIP", BtnKind::Ghost, g.C(Hit::ExportZip).enabled,
               g.hover == Hit::ExportZip, g.pressed == Hit::ExportZip);

    if (g.busy.load()) {
        const RectF pr = g.progressRect;
        Font lf = MakeFont(S(12.0f));
        const int pct = g.progressTotal > 0 ? (int)llround(100.0 * g.progressDone / g.progressTotal) : 0;
        UiText(gfx, g.progressLabel, lf, Rgb(0x93a0b4), RectF(pr.X, pr.Y, pr.Width - S(50), S(18)), StringAlignmentNear);
        UiText(gfx, FormatString(L"%d%%", pct), lf, Rgb(0x93a0b4), RectF(pr.X, pr.Y, pr.Width, S(18)), StringAlignmentFar);
        const RectF bar(pr.X, pr.Y + S(26), pr.Width, S(8));
        FillRound(gfx, bar, S(4), Rgb(0x1e2633));
        if (pct > 0) {
            const float fw = std::max(S(8.0f), bar.Width * (pct / 100.0f));
            FillRoundGradient(gfx, RectF(bar.X, bar.Y, std::min(fw, bar.Width), bar.Height), S(4), 0x5aa9ff, 0x7c5cff);
        }
    }

    if (!g.status.empty()) {
        Font sf = MakeFont(S(12.5f));
        const Color sc = g.statusError ? Rgb(0xff9d9d) : Rgb(0x9fb0c6);
        UiText(gfx, g.status, sf, sc, g.statusRect, StringAlignmentNear, StringAlignmentNear, true, true);
    }

    {
        const RectF tr = g.previewTitleRect;
        SolidBrush dotBrush(Rgb(0x5aa9ff));
        const float dr = S(4);
        gfx.FillEllipse(&dotBrush, tr.X, tr.Y + tr.Height / 2.0f - dr, dr * 2, dr * 2);
        Font tf = MakeFont(S(14.0f), FontStyleBold);
        UiText(gfx, L"Preview", tf, Rgb(0xe8ecf2), RectF(tr.X + S(16), tr.Y, tr.Width - S(16), tr.Height), StringAlignmentNear);
    }

    {
        const RectF st = g.stageRect;
        FillRound(gfx, st, S(12), Rgb(0x0a0d12));
        StrokeRound(gfx, st, S(12), Rgb(0x1b2230));
        if (g.preview && g.sheet) {
            GraphicsPath clip;
            MakeRound(clip, RectF(st.X + 1, st.Y + 1, st.Width - 2, st.Height - 2), S(11));
            const GraphicsState saved = gfx.Save();
            gfx.SetClip(&clip);
            const float dx = st.X + (st.Width - g.previewW) / 2.0f;
            const float dy = st.Y + (st.Height - g.previewH) / 2.0f;
            gfx.DrawImage(g.preview, RectF(dx, dy, (REAL)g.previewW, (REAL)g.previewH));
            gfx.Restore(saved);
        } else {
            Font f1 = MakeFont(S(15.0f), FontStyleBold);
            Font f2 = MakeFont(S(12.8f));
            const float cy = st.Y + st.Height / 2.0f;
            UiText(gfx, L"No frames yet", f1, Rgb(0xb9c4d4), RectF(st.X + S(20), cy - S(40), st.Width - S(40), S(26)),
                   StringAlignmentCenter);
            UiText(gfx, L"Open a video and click Extract frames. You will get one numbered frame sheet with the time of each shot.",
                   f2, Rgb(0x7d8a9e), RectF(st.X + S(30), cy - S(8), st.Width - S(60), S(48)), StringAlignmentCenter,
                   StringAlignmentCenter, true);
        }
    }

    if (!g.hint.empty()) {
        Font hf = MakeFont(S(12.0f));
        UiText(gfx, g.hint, hf, Rgb(0x8493a8), g.hintRect, StringAlignmentCenter, StringAlignmentCenter, false, true);
    }
}

void OnPaint(HWND hwnd) {
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(hwnd, &ps);
    ComputeLayout();
    RECT rc;
    GetClientRect(hwnd, &rc);
    const int W = rc.right - rc.left;
    const int H = rc.bottom - rc.top;
    if (W > 0 && H > 0) {
        HDC mem = CreateCompatibleDC(hdc);
        HBITMAP bmp = CreateCompatibleBitmap(hdc, W, H);
        HGDIOBJ old = SelectObject(mem, bmp);
        {
            Graphics gfx(mem);
            gfx.SetSmoothingMode(SmoothingModeAntiAlias);
            gfx.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
            gfx.SetInterpolationMode(InterpolationModeHighQualityBicubic);
            gfx.SetPixelOffsetMode(PixelOffsetModeHighQuality);
            DrawUI(gfx, W, H);
        }
        BitBlt(hdc, 0, 0, W, H, mem, 0, 0, SRCCOPY);
        SelectObject(mem, old);
        DeleteObject(bmp);
        DeleteDC(mem);
    }
    EndPaint(hwnd, &ps);
}

Hit HitTest(int x, int y) {
    for (int i = 0; i < (int)Hit::Count; i++) {
        const Control& c = g.ctrl[(size_t)i];
        if (c.rect.Width > 0.0f && (float)x >= c.rect.X && (float)x < c.rect.X + c.rect.Width && (float)y >= c.rect.Y &&
            (float)y < c.rect.Y + c.rect.Height) {
            return (Hit)i;
        }
    }
    return Hit::None;
}

void SettingsChanged() {
    if (!g.frames.empty()) {
        RebuildSheet();
        g.status.clear();
        g.statusError = false;
    }
    InvalidateRect(g.hwnd, nullptr, FALSE);
}

void AfterCountChange() {
    if (!g.frames.empty() && (int)g.frames.size() != g.frameCount) {
        g.status = L"Frame count changed. Click Extract frames to rebuild the sheet.";
        g.statusError = false;
    }
    InvalidateRect(g.hwnd, nullptr, FALSE);
}

void Activate(Hit h) {
    if (h != Hit::None && !g.C(h).enabled) return;
    switch (h) {
        case Hit::Open: {
            std::wstring path;
            if (OpenVideoDialog(g.hwnd, path)) LoadVideoFile(path);
            break;
        }
        case Hit::Extract: StartExtract(); break;
        case Hit::Cancel: g.cancelFlag = true; break;
        case Hit::SaveSheet: SaveSheetDialog(); break;
        case Hit::ExportZip: ExportZipDialog(); break;
        case Hit::FramesPrev:
            if (g.frameCount > 2) g.frameCount--;
            AfterCountChange();
            break;
        case Hit::FramesNext:
            if (g.frameCount < 40) g.frameCount++;
            AfterCountChange();
            break;
        case Hit::ColsPrev:
            if (g.colsIndex > 0) g.colsIndex--;
            SettingsChanged();
            break;
        case Hit::ColsNext:
            if (g.colsIndex < kColsCount - 1) g.colsIndex++;
            SettingsChanged();
            break;
        case Hit::WidthPrev:
            if (g.widthIndex > 0) g.widthIndex--;
            SettingsChanged();
            break;
        case Hit::WidthNext:
            if (g.widthIndex < 3) g.widthIndex++;
            SettingsChanged();
            break;
        case Hit::FormatPrev:
            if (g.formatIndex > 0) g.formatIndex--;
            SettingsChanged();
            break;
        case Hit::FormatNext:
            if (g.formatIndex < 1) g.formatIndex++;
            SettingsChanged();
            break;
        case Hit::ToggleNumbers:
            g.showNumbers = !g.showNumbers;
            SettingsChanged();
            break;
        case Hit::ToggleTime:
            g.showTime = !g.showTime;
            SettingsChanged();
            break;
        case Hit::ToggleLight:
            g.light = !g.light;
            SettingsChanged();
            break;
        default: break;
    }
    InvalidateRect(g.hwnd, nullptr, FALSE);
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_ERASEBKGND: return 1;
        case WM_PAINT:
            OnPaint(hwnd);
            return 0;
        case WM_SIZE: {
            g.cw = LOWORD(lParam);
            g.ch = HIWORD(lParam);
            ComputeLayout();
            UpdatePreview();
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        case WM_MOUSEMOVE: {
            if (!g.tracking) {
                TRACKMOUSEEVENT tme;
                tme.cbSize = sizeof(tme);
                tme.dwFlags = TME_LEAVE;
                tme.hwndTrack = hwnd;
                tme.dwHoverTime = 0;
                TrackMouseEvent(&tme);
                g.tracking = true;
            }
            Hit h = HitTest(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
            if (h != Hit::None && !g.C(h).enabled) h = Hit::None;
            if (h != g.hover) {
                g.hover = h;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            g.tracking = false;
            if (g.hover != Hit::None) {
                g.hover = Hit::None;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        case WM_LBUTTONDOWN: {
            Hit h = HitTest(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
            if (h != Hit::None && g.C(h).enabled) {
                g.pressed = h;
                SetCapture(hwnd);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        case WM_LBUTTONUP: {
            const Hit was = g.pressed;
            g.pressed = Hit::None;
            if (was != Hit::None) {
                if (GetCapture() == hwnd) ReleaseCapture();
                const Hit h = HitTest(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
                InvalidateRect(hwnd, nullptr, FALSE);
                if (h == was) Activate(was);
            }
            return 0;
        }
        case WM_CAPTURECHANGED:
            g.pressed = Hit::None;
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        case WM_KEYDOWN:
            if (wParam == VK_ESCAPE && g.busy.load()) g.cancelFlag = true;
            return 0;
        case WM_SETCURSOR:
            if (LOWORD(lParam) == HTCLIENT && g.hover != Hit::None) {
                SetCursor(LoadCursorW(nullptr, IDC_HAND));
                return TRUE;
            }
            break;
        case WM_GETMINMAXINFO: {
            auto* mmi = (MINMAXINFO*)lParam;
            mmi->ptMinTrackSize.x = (LONG)S(1020.0f);
            mmi->ptMinTrackSize.y = (LONG)S(780.0f);
            return 0;
        }
        case WM_DPICHANGED: {
            g.scale = (float)HIWORD(wParam) / 96.0f;
            RECT* suggested = (RECT*)lParam;
            SetWindowPos(hwnd, nullptr, suggested->left, suggested->top, suggested->right - suggested->left,
                         suggested->bottom - suggested->top, SWP_NOZORDER | SWP_NOACTIVATE);
            return 0;
        }
        case WM_APP_PROGRESS: {
            g.progressDone = (int)wParam;
            g.progressTotal = (int)lParam > 0 ? (int)lParam : 1;
            if (g.progressDone >= g.progressTotal) {
                g.progressLabel = L"Building the sheet...";
            } else {
                g.progressLabel = FormatString(L"Extracting frame %d of %d...", g.progressDone + 1, g.progressTotal);
            }
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        case WM_APP_DONE:
            FinishExtract((DecodeResult*)lParam);
            return 0;
        case WM_DESTROY:
            g.cancelFlag = true;
            if (g.worker.joinable()) g.worker.join();
            ClearResult();
            PostQuitMessage(0);
            return 0;
        default: break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

int BatchMain(const std::vector<std::wstring>& args) {
    if (args.size() < 3) return 2;
    const std::wstring video = args[1];
    const std::wstring outPath = args[2];
    int count = 12;
    int cols = 0;
    int width = 360;
    bool showNumbers = true;
    bool showTime = true;
    bool light = false;
    bool jpeg = false;
    std::wstring zipPath;

    for (size_t i = 3; i < args.size(); i++) {
        const std::wstring& a = args[i];
        if (a == L"--frames" && i + 1 < args.size()) count = _wtoi(args[++i].c_str());
        else if (a == L"--cols" && i + 1 < args.size()) {
            const std::wstring v = args[++i];
            cols = (v == L"auto") ? 0 : _wtoi(v.c_str());
        } else if (a == L"--width" && i + 1 < args.size()) width = _wtoi(args[++i].c_str());
        else if (a == L"--no-numbers") showNumbers = false;
        else if (a == L"--no-time") showTime = false;
        else if (a == L"--light") light = true;
        else if (a == L"--jpeg") jpeg = true;
        else if (a == L"--zip" && i + 1 < args.size()) zipPath = args[++i];
    }

    wchar_t extBuf[16] = L"";
    const wchar_t* extRaw = PathFindExtensionW(outPath.c_str());
    if (extRaw) wcsncpy_s(extBuf, extRaw, _TRUNCATE);
    for (wchar_t* p = extBuf; *p; ++p) *p = (wchar_t)towlower(*p);
    const std::wstring outExt = extBuf;
    if (outExt == L".jpg" || outExt == L".jpeg") jpeg = true;

    if (cols < 0 || cols > 6) cols = 0;
    if (width < 100) width = 100;
    if (width > 1200) width = 1200;

    DecodeResult r = DecodeVideoFrames(video, count, nullptr);
    if (!r.ok) {
        FreeFrames(r.frames);
        return 1;
    }

    SheetOptions opt;
    opt.columns = cols;
    opt.cellWidth = width;
    opt.showNumbers = showNumbers;
    opt.showTime = showTime;
    opt.light = light;
    opt.format = jpeg ? ImageFormat::Jpeg : ImageFormat::Png;

    int outCols = 0;
    int outRows = 0;
    Bitmap* sheet = RenderSheet(r.frames, r.info, BaseName(video), opt, outCols, outRows);
    int rc = 1;
    if (sheet) {
        std::vector<uint8_t> bytes;
        if (EncodeBitmap(sheet, opt.format, bytes, 92) && WriteAllBytes(outPath, bytes)) rc = 0;
        delete sheet;
    }
    if (rc == 0 && !zipPath.empty()) {
        std::vector<std::pair<std::wstring, std::vector<uint8_t>>> files;
        const wchar_t* fext = jpeg ? L"jpg" : L"png";
        for (size_t i = 0; i < r.frames.size(); i++) {
            std::vector<uint8_t> bytes;
            if (!EncodeBitmap(r.frames[i].bitmap, opt.format, bytes, 92)) {
                rc = 1;
                break;
            }
            files.emplace_back(FormatString(L"frame-%02d.%s", (int)i + 1, fext), std::move(bytes));
        }
        std::vector<uint8_t> zip;
        if (rc == 0 && (!BuildZip(files, zip) || !WriteAllBytes(zipPath, zip))) rc = 1;
    }
    FreeFrames(r.frames);
    return rc;
}

int RunGui(HINSTANCE hinst, int show) {
    WNDCLASSEXW wc;
    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hinst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = L"FramesMainWindow";
    if (!RegisterClassExW(&wc)) return 1;

    const UINT dpi = GetDpiForSystem();
    g.scale = dpi > 0 ? (float)dpi / 96.0f : 1.0f;

    RECT rc;
    rc.left = 0;
    rc.top = 0;
    rc.right = (LONG)(1200 * g.scale);
    rc.bottom = (LONG)(800 * g.scale);
    AdjustWindowRectEx(&rc, WS_OVERLAPPEDWINDOW, FALSE, 0);
    const int w = rc.right - rc.left;
    const int h = rc.bottom - rc.top;
    const int sw = GetSystemMetrics(SM_CXSCREEN);
    const int sh = GetSystemMetrics(SM_CYSCREEN);
    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"Frames - Video to Numbered Frame Sheet", WS_OVERLAPPEDWINDOW,
                                (sw - w) / 2, (sh - h) / 2, w, h, nullptr, nullptr, hinst, nullptr);
    if (!hwnd) return 1;
    g.hwnd = hwnd;
    ShowWindow(hwnd, show);
    UpdateWindow(hwnd);
    if (!g.pendingOpen.empty()) {
        std::wstring path = g.pendingOpen;
        g.pendingOpen.clear();
        LoadVideoFile(path);
    }

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return (int)msg.wParam;
}

}

int WINAPI wWinMain(HINSTANCE hinst, HINSTANCE, PWSTR, int show) {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::vector<std::wstring> args;
    for (int i = 1; i < argc; i++) args.emplace_back(argv[i]);
    if (argv) LocalFree(argv);

    typedef BOOL(WINAPI * SetDpiCtxFn)(DPI_AWARENESS_CONTEXT);
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    auto setDpiCtx = (SetDpiCtxFn)GetProcAddress(user32, "SetProcessDpiAwarenessContext");
    if (setDpiCtx) setDpiCtx(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    else SetProcessDPIAware();

    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    MFStartup(MF_VERSION);

    GdiplusStartupInput gsi;
    ULONG_PTR gdipToken = 0;
    GdiplusStartup(&gdipToken, &gsi, nullptr);

    int exitCode = 0;
    if (!args.empty() && args[0] == L"--batch") {
        exitCode = BatchMain(args);
    } else {
        for (const std::wstring& a : args) {
            if (!a.empty() && a[0] != L'-' && GetFileAttributesW(a.c_str()) != INVALID_FILE_ATTRIBUTES) {
                g.pendingOpen = a;
                break;
            }
        }
        exitCode = RunGui(hinst, show);
    }

    GdiplusShutdown(gdipToken);
    MFShutdown();
    CoUninitialize();
    return exitCode;
}


