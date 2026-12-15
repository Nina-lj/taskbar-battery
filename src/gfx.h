#pragma once

#include "app.h"

typedef unsigned long PROPID;
#include <gdiplus.h>

#include <initializer_list>
#include <memory>

namespace gfx {

using namespace Gdiplus;

constexpr wchar_t kMouse = 0xE962;
constexpr wchar_t kKeyboard = 0xE765;
constexpr wchar_t kHeadset = 0xE7F6;
constexpr wchar_t kGamepad = 0xE7FC;
constexpr wchar_t kBluetooth = 0xE702;
constexpr wchar_t kDevice = 0xE772;
constexpr wchar_t kBolt = 0xE945;
constexpr wchar_t kCheck = 0xE73E;
constexpr wchar_t kRefresh = 0xE72C;
constexpr wchar_t kSettings = 0xE713;

inline bool SystemDark() {
    DWORD light = 1;
    DWORD size = sizeof(light);
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
        L"SystemUsesLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &size);
    return light == 0;
}

struct Palette {
    Color text, secondary, tertiary;
    Color accent, critical, success;
    Color hover, pressed, divider, tile, footer;
    Color surface, border;
    Color sony, xbox;
    Color tint;
};

inline Palette Colors(bool dark) {
    if (dark)
        return {
            Color(255, 255, 255, 255), Color(200, 255, 255, 255), Color(139, 255, 255, 255),
            Color(255, 0x60, 0xCD, 0xFF), Color(255, 0xFF, 0x99, 0xA4), Color(255, 0x6C, 0xCB, 0x5F),
            Color(24, 255, 255, 255), Color(14, 255, 255, 255), Color(24, 255, 255, 255), Color(16, 255, 255, 255),
            Color(56, 0, 0, 0),
            Color(255, 0x2B, 0x2B, 0x2B), Color(255, 0x45, 0x45, 0x45),
            Color(255, 0x4D, 0xA3, 0xFF), Color(255, 0x6C, 0xCB, 0x5F),
            Color(200, 0x2A, 0x2A, 0x2A),
        };
    return {
        Color(228, 0, 0, 0), Color(155, 0, 0, 0), Color(112, 0, 0, 0),
        Color(255, 0x00, 0x5F, 0xB8), Color(255, 0xC4, 0x2B, 0x1C), Color(255, 0x0F, 0x7B, 0x0F),
        Color(14, 0, 0, 0), Color(8, 0, 0, 0), Color(20, 0, 0, 0), Color(170, 255, 255, 255),
        Color(14, 0, 0, 0),
        Color(255, 0xF3, 0xF3, 0xF3), Color(255, 0xE0, 0xE0, 0xE0),
        Color(255, 0x00, 0x70, 0xD1), Color(255, 0x10, 0x7C, 0x10),
        Color(216, 0xFA, 0xFA, 0xFA),
    };
}

inline Color Fade(const Color& c, REAL f) {
    return Color((BYTE)(c.GetA() * (f < 0 ? 0 : f > 1 ? 1 : f)), c.GetR(), c.GetG(), c.GetB());
}

inline bool HasFamily(const wchar_t* name) {
    FontFamily family(name);
    return family.GetLastStatus() == Ok;
}

inline const wchar_t* Pick(std::initializer_list<const wchar_t*> names) {
    for (auto name : names)
        if (HasFamily(name)) return name;
    return L"Segoe UI";
}

inline const wchar_t* FaceText() {
    static const wchar_t* face = Pick({ L"Segoe UI Variable Text", L"Segoe UI" });
    return face;
}

inline const wchar_t* FaceStrong() {
    static const wchar_t* face = Pick({ L"Segoe UI Variable Text Semibold", L"Segoe UI Semibold" });
    return face;
}

inline const wchar_t* FaceNumber() {
    static const wchar_t* face = Pick({ L"Segoe UI Variable Display Semib", L"Segoe UI Semibold" });
    return face;
}

inline const wchar_t* FaceCjk() {
    static const wchar_t* face = Pick({ L"Microsoft YaHei UI", L"Microsoft YaHei", L"Segoe UI" });
    return face;
}

inline bool Cjk(const std::wstring& s) {
    for (wchar_t c : s)
        if (c >= 0x2E80) return true;
    return false;
}

inline std::unique_ptr<Font> FontFor(const std::wstring& s, REAL px, bool strong = false) {
    if (Cjk(s)) return std::make_unique<Font>(FaceCjk(), px, strong ? FontStyleBold : FontStyleRegular, UnitPixel);
    return std::make_unique<Font>(strong ? FaceStrong() : FaceText(), px, FontStyleRegular, UnitPixel);
}

inline SizeF Measure(Graphics& g, const std::wstring& s, const Font& font) {
    StringFormat fmt(StringFormat::GenericTypographic());
    fmt.SetFormatFlags(fmt.GetFormatFlags() | StringFormatFlagsNoWrap | StringFormatFlagsMeasureTrailingSpaces);
    RectF out;
    g.MeasureString(s.c_str(), (INT)s.size(), &font, PointF(0, 0), &fmt, &out);
    return SizeF(out.Width, out.Height);
}

inline void Draw(Graphics& g, const std::wstring& s, const Font& font, const Color& color, const RectF& box,
    StringAlignment h = StringAlignmentNear, StringAlignment v = StringAlignmentCenter, bool ellipsis = false) {
    StringFormat fmt(StringFormat::GenericTypographic());
    fmt.SetFormatFlags(fmt.GetFormatFlags() | StringFormatFlagsNoWrap);
    fmt.SetAlignment(h);
    fmt.SetLineAlignment(v);
    if (ellipsis) fmt.SetTrimming(StringTrimmingEllipsisCharacter);
    SolidBrush brush(color);
    g.DrawString(s.c_str(), (INT)s.size(), &font, box, &fmt, &brush);
}

inline void Icon(Graphics& g, wchar_t glyph, REAL px, const Color& color, PointF center) {
    FontFamily family(IconFontName());
    StringFormat fmt(StringFormat::GenericTypographic());
    GraphicsPath path;
    path.AddString(&glyph, 1, &family, FontStyleRegular, px, PointF(0, 0), &fmt);
    RectF ink;
    path.GetBounds(&ink);
    Matrix shift;
    shift.Translate(center.X - (ink.X + ink.Width / 2), center.Y - (ink.Y + ink.Height / 2));
    path.Transform(&shift);
    SolidBrush brush(color);
    g.FillPath(&brush, &path);
}

inline void Round(GraphicsPath& path, const RectF& r, REAL radius) {
    REAL d = radius * 2;
    if (d > r.Width) d = r.Width;
    if (d > r.Height) d = r.Height;
    if (d <= 0) {
        path.AddRectangle(r);
        return;
    }
    path.AddArc(r.X, r.Y, d, d, 180, 90);
    path.AddArc(r.X + r.Width - d, r.Y, d, d, 270, 90);
    path.AddArc(r.X + r.Width - d, r.Y + r.Height - d, d, d, 0, 90);
    path.AddArc(r.X, r.Y + r.Height - d, d, d, 90, 90);
    path.CloseFigure();
}

inline void FillRound(Graphics& g, const Color& color, const RectF& r, REAL radius) {
    if (!color.GetA() || r.Width <= 0 || r.Height <= 0) return;
    GraphicsPath path;
    Round(path, r, radius);
    SolidBrush brush(color);
    g.FillPath(&brush, &path);
}

inline void StrokeRound(Graphics& g, const Color& color, REAL width, const RectF& r, REAL radius) {
    GraphicsPath path;
    Round(path, r, radius);
    Pen pen(color, width);
    g.DrawPath(&pen, &path);
}

inline void Battery(Graphics& g, const RectF& box, int percent, const Color& outline, const Color& fill, REAL stroke) {
    REAL nub = std::max(stroke * 1.6f, box.Height * 0.16f);
    RectF body(box.X + stroke / 2, box.Y + stroke / 2, box.Width - nub - stroke, box.Height - stroke);
    StrokeRound(g, outline, stroke, body, box.Height * 0.26f);
    RectF tip(body.GetRight() + stroke * 0.6f, box.Y + box.Height * 0.32f, nub - stroke * 0.6f, box.Height * 0.36f);
    FillRound(g, outline, tip, tip.Width * 0.5f);
    if (percent <= 0) return;
    REAL inset = stroke * 1.6f;
    REAL full = body.Width - inset * 2;
    RectF level(body.X + inset, body.Y + inset, std::max(1.f, full * std::min(percent, 100) / 100.f), body.Height - inset * 2);
    FillRound(g, fill, level, level.Height * 0.2f);
}

inline wchar_t GlyphOf(const std::wstring& kind) {
    if (kind == L"mouse") return kMouse;
    if (kind == L"keyboard") return kKeyboard;
    if (kind == L"headset") return kHeadset;
    if (kind == L"gamepad" || kind == L"controller" || kind == L"dualsense" || kind == L"xbox") return kGamepad;
    if (kind == L"bluetooth") return kBluetooth;
    if (kind == L"device") return kDevice;
    return 0;
}

inline wchar_t Glyph(const Device& d) {
    std::wstring over = IconOf(d.key);
    wchar_t picked = over.empty() ? 0 : GlyphOf(over);
    if (picked) return picked;
    picked = GlyphOf(d.kind);
    return picked ? picked : kDevice;
}

inline Color GlyphColor(const Device& d, const Palette& pal) {
    if (Cfg().brandColors && d.kind == L"dualsense") return pal.sony;
    if (Cfg().brandColors && d.kind == L"xbox") return pal.xbox;
    return pal.text;
}

inline bool Low(const Device& d) { return d.percent >= 0 && d.percent <= AlertFor(d.key) && !d.charging; }

inline Color LevelColor(const Palette& pal, const Device& d) {
    if (d.charging) return d.full ? pal.success : pal.accent;
    if (Low(d)) return pal.critical;
    return pal.text;
}

inline std::wstring PercentText(const Device& d, bool sign = true) {
    if (d.offline || d.percent < 0) return L"—";
    return std::to_wstring(d.percent) + (sign ? L"%" : L"");
}

inline std::wstring BudsText(const std::wstring& via) {
    std::wstring out;
    size_t start = 0;
    while (start <= via.size()) {
        size_t end = via.find(L", ", start);
        std::wstring part = via.substr(start, end == std::wstring::npos ? std::wstring::npos : end - start);
        start = end == std::wstring::npos ? via.size() + 1 : end + 2;
        if (part.find(L"—") != std::wstring::npos) continue;
        if (part.rfind(L"L ", 0) == 0) part = L"左耳 " + part.substr(2);
        else if (part.rfind(L"R ", 0) == 0) part = L"右耳 " + part.substr(2);
        else if (part.rfind(L"case ", 0) == 0) part = L"充电盒 " + part.substr(5);
        out += (out.empty() ? L"" : L" · ") + part;
    }
    return out;
}

inline std::wstring ViaText(std::wstring via) {
    if (via.rfind(L"L ", 0) == 0 && via.find(L", R ") != std::wstring::npos) return BudsText(via);
    auto swap = [&](const wchar_t* from, const wchar_t* to) {
        size_t at = via.find(from);
        if (at != std::wstring::npos) via.replace(at, wcslen(from), to);
    };
    swap(L"Bluetooth LE", L"低功耗蓝牙");
    swap(L"Bluetooth", L"蓝牙");
    swap(L"USB cable", L"USB 有线");
    swap(L" receiver", L" 接收器");
    swap(L"wired", L"有线");
    return via;
}

inline std::wstring StatusText(const Device& d) {
    if (d.offline) return L"未连接";
    if (d.charging && d.full) return L"已充满";
    if (d.charging) return L"充电中";
    if (!d.live) return L"休眠中";
    if (Low(d)) return L"电量低";
    return L"";
}

inline Color StatusColor(const Device& d, const Palette& pal) {
    if (d.charging) return d.full ? pal.success : pal.accent;
    if (!d.offline && d.live && Low(d)) return pal.critical;
    return pal.secondary;
}

}  // namespace gfx
