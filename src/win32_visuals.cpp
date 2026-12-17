#include "win32_visuals.h"

#include <uxtheme.h>
#include <windowsx.h>
#include <objidl.h>  // GDI+ needs PROPID and IStream, which WIN32_LEAN_AND_MEAN leaves out
#include <gdiplus.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace visuals {
namespace {
namespace gp = Gdiplus;
namespace flat = Gdiplus::DllExports;
constexpr wchar_t hot_property[] = L"visuals.hot";
constexpr wchar_t sort_property[] = L"visuals.sort";
constexpr float pi = 3.14159265358979f;

// GDI+ starts once on first use without its background thread; nothing it needs that
// thread for (image codecs) is used here.
bool gdiplus_ready() {
    static const bool ready = [] {
        gp::GdiplusStartupInput input;
        input.GdiplusVersion = 1;
        input.DebugEventCallback = nullptr;
        input.SuppressBackgroundThread = TRUE;
        input.SuppressExternalCodecs = TRUE;
        gp::GdiplusStartupOutput output{};
        ULONG_PTR token = 0;
        if (gp::GdiplusStartup(&token, &input, &output) != gp::Ok) return false;
        static ULONG_PTR hook = 0;
        if (output.NotificationHook) output.NotificationHook(&hook);
        return true;
    }();
    return ready;
}

gp::ARGB argb(COLORREF c) {
    return 0xFF000000u | (gp::ARGB(GetRValue(c)) << 16) | (gp::ARGB(GetGValue(c)) << 8) | GetBValue(c);
}

struct Brush {
    gp::GpBrush* handle = nullptr;
    explicit Brush(COLORREF c) {
        gp::GpSolidFill* solid = nullptr;
        if (flat::GdipCreateSolidFill(argb(c), &solid) == gp::Ok) handle = solid;
    }
    Brush(float top, float bottom, COLORREF from, COLORREF to) {
        const gp::PointF a(0.f, top), b(0.f, std::max(bottom, top + 1.f));
        gp::GpLineGradient* gradient = nullptr;
        if (flat::GdipCreateLineBrush(&a, &b, argb(from), argb(to), gp::WrapModeTileFlipXY, &gradient) == gp::Ok)
            handle = gradient;
    }
    ~Brush() { if (handle) flat::GdipDeleteBrush(handle); }
    Brush(const Brush&) = delete;
    Brush& operator=(const Brush&) = delete;
};

struct Pen {
    gp::GpPen* handle = nullptr;
    Pen(COLORREF c, float width, bool rounded) {
        if (flat::GdipCreatePen1(argb(c), width, gp::UnitPixel, &handle) != gp::Ok) { handle = nullptr; return; }
        if (rounded) {
            flat::GdipSetPenLineCap197819(handle, gp::LineCapRound, gp::LineCapRound, gp::DashCapRound);
            flat::GdipSetPenLineJoin(handle, gp::LineJoinRound);
        }
    }
    ~Pen() { if (handle) flat::GdipDeletePen(handle); }
    Pen(const Pen&) = delete;
    Pen& operator=(const Pen&) = delete;
};

struct Path {
    gp::GpPath* handle = nullptr;
    Path() { if (flat::GdipCreatePath(gp::FillModeWinding, &handle) != gp::Ok) handle = nullptr; }
    ~Path() { if (handle) flat::GdipDeletePath(handle); }
    Path(const Path&) = delete;
    Path& operator=(const Path&) = delete;
};

void rounded_figure(gp::GpPath* path, float l, float t, float r, float b, float radius) {
    radius = std::max(0.f, std::min(radius, std::min(r - l, b - t) / 2));
    if (radius < 0.05f) { flat::GdipAddPathRectangle(path, l, t, r - l, b - t); return; }
    const float d = radius * 2;
    flat::GdipStartPathFigure(path);
    flat::GdipAddPathArc(path, l, t, d, d, 180, 90);
    flat::GdipAddPathArc(path, r - d, t, d, d, 270, 90);
    flat::GdipAddPathArc(path, r - d, b - d, d, d, 0, 90);
    flat::GdipAddPathArc(path, l, b - d, d, d, 90, 90);
    flat::GdipClosePathFigure(path);
}

UINT window_dpi(HWND h) {
    const auto dpi = GetDpiForWindow(h);
    return dpi ? dpi : 96;
}

LRESULT CALLBACK hover_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
    switch (msg) {
    case WM_MOUSEMOVE:
        if (!GetPropW(h, hot_property)) {
            SetPropW(h, hot_property, HANDLE(1));
            TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, h, 0};
            TrackMouseEvent(&track);
            InvalidateRect(h, nullptr, FALSE);
        }
        break;
    case WM_MOUSELEAVE:
        RemovePropW(h, hot_property);
        InvalidateRect(h, nullptr, FALSE);
        break;
    case WM_ERASEBKGND:
        return 1;
    case WM_NCDESTROY:
        RemovePropW(h, hot_property);
        RemoveWindowSubclass(h, hover_proc, 1);
        break;
    }
    return DefSubclassProc(h, msg, wp, lp);
}

std::wstring combo_text(HWND combo, int index) {
    if (index < 0) return {};
    const auto length = SendMessageW(combo, CB_GETLBTEXTLEN, WPARAM(index), 0);
    if (length == CB_ERR) return {};
    std::wstring value(std::size_t(length) + 1, L'\0');
    SendMessageW(combo, CB_GETLBTEXT, WPARAM(index), LPARAM(value.data()));
    value.resize(std::size_t(length));
    return value;
}

LRESULT CALLBACK combo_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        const auto dc = BeginPaint(h, &ps);
        RECT client{};
        GetClientRect(h, &client);
        HDC buffered = nullptr;
        const auto buffer = BeginBufferedPaint(dc, &client, BPBF_TOPDOWNDIB, nullptr, &buffered);
        const auto draw = buffer ? buffered : dc;
        const auto dpi = window_dpi(h);
        const bool enabled = IsWindowEnabled(h) != FALSE;
        const bool open = SendMessageW(h, CB_GETDROPPEDSTATE, 0, 0) != FALSE;
        fill(draw, client, paper);
        {
            Canvas canvas(draw, client);
            field(canvas, client, enabled && (GetFocus() == h || open), enabled && GetPropW(h, hot_property), dpi);
            const int glyph = scale(14, dpi);
            const RECT box{client.right - scale(14, dpi) - glyph, (client.top + client.bottom - glyph) / 2,
                           client.right - scale(14, dpi), (client.top + client.bottom + glyph) / 2};
            icon(canvas, Icon::chevron_down, box, enabled ? muted : faint, dpi);
        }
        auto label = client;
        label.left += scale(14, dpi);
        label.right -= scale(38, dpi);
        text(draw, label, combo_text(h, int(SendMessageW(h, CB_GETCURSEL, 0, 0))),
             HFONT(SendMessageW(h, WM_GETFONT, 0, 0)), enabled ? ink : faint,
             DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
        if (buffer) EndBufferedPaint(buffer, TRUE);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_MOUSEMOVE:
        if (!GetPropW(h, hot_property)) {
            SetPropW(h, hot_property, HANDLE(1));
            TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, h, 0};
            TrackMouseEvent(&track);
            InvalidateRect(h, nullptr, FALSE);
        }
        break;
    case WM_MOUSELEAVE:
        RemovePropW(h, hot_property);
        InvalidateRect(h, nullptr, FALSE);
        break;
    case WM_SETFOCUS: case WM_KILLFOCUS: case WM_ENABLE: case CB_SETCURSEL: case WM_LBUTTONDOWN: {
        const auto result = DefSubclassProc(h, msg, wp, lp);
        InvalidateRect(h, nullptr, FALSE);
        return result;
    }
    case WM_NCDESTROY:
        RemovePropW(h, hot_property);
        RemoveWindowSubclass(h, combo_proc, 2);
        break;
    }
    return DefSubclassProc(h, msg, wp, lp);
}

LRESULT header_draw(HWND header, NMCUSTOMDRAW& draw, HFONT font) {
    const auto dpi = window_dpi(header);
    if (draw.dwDrawStage == CDDS_PREPAINT) {
        RECT client{};
        GetClientRect(header, &client);
        fill(draw.hdc, client, paper);
        return CDRF_NOTIFYITEMDRAW | CDRF_NOTIFYPOSTPAINT;
    }
    if (draw.dwDrawStage == CDDS_POSTPAINT) {
        RECT client{};
        GetClientRect(header, &client);
        fill(draw.hdc, {client.left, client.bottom - 1, client.right, client.bottom}, divider);
        return CDRF_DODEFAULT;
    }
    if (draw.dwDrawStage != CDDS_ITEMPREPAINT) return CDRF_DODEFAULT;
    auto r = draw.rc;
    fill(draw.hdc, r, (draw.uItemState & CDIS_SELECTED) ? hover : paper);
    wchar_t label[128]{};
    HDITEMW item{};
    item.mask = HDI_TEXT | HDI_FORMAT;
    item.pszText = label;
    item.cchTextMax = int(std::size(label));
    Header_GetItem(header, int(draw.dwItemSpec), &item);
    const auto list = GetParent(header);
    const auto sorted = int(INT_PTR(GetPropW(list, sort_property)));
    const bool is_sorted = sorted && std::abs(sorted) - 1 == int(draw.dwItemSpec);
    const bool right = (item.fmt & HDF_JUSTIFYMASK) == HDF_RIGHT;
    auto label_box = r;
    label_box.left += scale(8, dpi);
    label_box.right -= scale(is_sorted ? 22 : 8, dpi);
    text(draw.hdc, label_box, label, font, (draw.uItemState & CDIS_HOT) ? ink : muted,
         DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX | (right ? DT_RIGHT : DT_LEFT));
    if (is_sorted) {
        const int size = scale(10, dpi), x = r.right - scale(18, dpi), y = (r.top + r.bottom - size) / 2;
        Canvas canvas(draw.hdc, r);
        const bool ascending = sorted > 0;
        const RECT box{x, y, x + size, y + size};
        canvas.path(box, [&](Figure& f, float ox, float oy, float s) {
            const float top = ascending ? 10.5f : 5.5f, bottom = ascending ? 5.5f : 10.5f;
            f.begin({ox + 3.5f * s, oy + top * s});
            f.line({ox + 8 * s, oy + bottom * s});
            f.line({ox + 12.5f * s, oy + top * s});
            f.end();
        }, muted, scalef(1.4f, dpi));
    }
    if (int(draw.dwItemSpec) + 1 < Header_GetItemCount(header))
        fill(draw.hdc, {r.right - 1, r.top + (r.bottom - r.top) / 4, r.right, r.bottom - (r.bottom - r.top) / 4}, divider);
    return CDRF_SKIPDEFAULT;
}

LRESULT CALLBACK list_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR data) {
    if (msg == WM_NOTIFY) {
        auto* hdr = reinterpret_cast<NMHDR*>(lp);
        if (hdr->hwndFrom == ListView_GetHeader(h) && hdr->code == NM_CUSTOMDRAW)
            return header_draw(hdr->hwndFrom, *reinterpret_cast<NMCUSTOMDRAW*>(lp), HFONT(data));
    } else if (msg == WM_NCDESTROY) {
        RemovePropW(h, sort_property);
        RemoveWindowSubclass(h, list_proc, 3);
    }
    return DefSubclassProc(h, msg, wp, lp);
}

constexpr wchar_t row_width_property[] = L"visuals.rowwidth";
constexpr wchar_t row_hot_property[] = L"visuals.rowhot";

void invalidate_row(HWND h, int index) {
    RECT row{};
    row.left = LVIR_BOUNDS;
    if (index < 0 || !DefSubclassProc(h, LVM_GETITEMRECT, WPARAM(index), LPARAM(&row))) return;
    RECT client{};
    GetClientRect(h, &client);
    row.left = client.left;
    row.right = client.right;
    InvalidateRect(h, &row, FALSE);
}

// See full_width_rows(). Runs before the control's own WM_PAINT, so the widened area becomes
// part of the update region its BeginPaint validates; nothing is painted twice.
LRESULT CALLBACK row_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR list) {
    if (list && msg != WM_PAINT && msg != WM_NCDESTROY && msg != LVM_GETHOTITEM && msg != LVM_GETITEMRECT) {
        // A list view changes its hot item without repainting it when the window moves under
        // a resting pointer or its items are replaced; the hover pill is drawn from the hot
        // item (row_hot), so a change repaints the two rows involved.
        const auto result = DefSubclassProc(h, msg, wp, lp);
        const auto hot = int(DefSubclassProc(h, LVM_GETHOTITEM, 0, 0));
        const auto previous = int(INT_PTR(GetPropW(h, row_hot_property))) - 2;
        if (hot != previous) {
            invalidate_row(h, previous);
            invalidate_row(h, hot);
            SetPropW(h, row_hot_property, HANDLE(INT_PTR(hot + 2)));
        }
        if (msg == WM_SIZE) {
            const auto width = INT_PTR(LOWORD(lp)) + 1;
            if (const auto before = INT_PTR(GetPropW(h, row_width_property)); before && before != width) InvalidateRect(h, nullptr, FALSE);
            SetPropW(h, row_width_property, HANDLE(width));
        }
        return result;
    }
    switch (msg) {
    case WM_PAINT: {
        if (wp) break;  // painting into a supplied DC: there is no update region to widen
        RECT client{};
        GetClientRect(h, &client);
        LONG top = client.top;
        if (const auto header = FindWindowExW(h, nullptr, WC_HEADERW, nullptr); header && IsWindowVisible(header)) {
            RECT box{};
            GetWindowRect(header, &box);
            MapWindowPoints(nullptr, h, reinterpret_cast<POINT*>(&box), 2);
            top = std::max(top, box.bottom);
        }
        const auto region = CreateRectRgn(0, 0, 0, 0);
        if (GetUpdateRgn(h, region, FALSE) > NULLREGION) {
            if (const auto size = GetRegionData(region, 0, nullptr)) {
                std::vector<std::uint8_t> data(size);
                auto* rgn = reinterpret_cast<RGNDATA*>(data.data());
                if (GetRegionData(region, size, rgn)) {
                    const auto* rects = reinterpret_cast<const RECT*>(rgn->Buffer);
                    for (DWORD i = 0; i < rgn->rdh.nCount; ++i) {
                        const RECT row{client.left, std::max(rects[i].top, top), client.right, rects[i].bottom};
                        if (row.top < row.bottom && (rects[i].left > client.left || rects[i].right < client.right))
                            InvalidateRect(h, &row, FALSE);
                    }
                }
            }
        }
        DeleteObject(region);
        break;
    }
    case WM_SIZE: {
        // Right-anchored content (the pill's end, chevrons, right-aligned details, ellipses)
        // moves whenever the width changes, including when a scroll bar appears.
        const auto width = INT_PTR(LOWORD(lp)) + 1;
        const auto previous = INT_PTR(GetPropW(h, row_width_property));
        if (previous && previous != width) InvalidateRect(h, nullptr, FALSE);
        SetPropW(h, row_width_property, HANDLE(width));
        break;
    }
    case WM_NCDESTROY:
        RemovePropW(h, row_width_property);
        RemovePropW(h, row_hot_property);
        RemoveWindowSubclass(h, row_proc, 4);
        break;
    }
    return DefSubclassProc(h, msg, wp, lp);
}
}  // namespace

void full_width_rows(HWND control) {
    RECT client{};
    GetClientRect(control, &client);
    SetPropW(control, row_width_property, HANDLE(INT_PTR(client.right - client.left) + 1));
    wchar_t name[32]{};
    GetClassNameW(control, name, 32);
    const bool list = _wcsicmp(name, WC_LISTVIEWW) == 0;
    if (list) SetPropW(control, row_hot_property, HANDLE(INT_PTR(ListView_GetHotItem(control) + 2)));
    SetWindowSubclass(control, row_proc, 4, list ? 1 : 0);
}

bool row_hot(HWND list, int index) { return index >= 0 && int(INT_PTR(GetPropW(list, row_hot_property))) - 2 == index; }

void fill(HDC dc, const RECT& rect, COLORREF c) {
    const auto previous = SetBkColor(dc, c);
    ExtTextOutW(dc, 0, 0, ETO_OPAQUE, &rect, nullptr, 0, nullptr);
    SetBkColor(dc, previous);
}

void text(HDC dc, RECT rect, const std::wstring& value, HFONT font, COLORREF c, UINT format) {
    const auto old = SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, c);
    DrawTextW(dc, value.c_str(), int(value.size()), &rect, format);
    SelectObject(dc, old);
}

SIZE measure(HDC dc, const std::wstring& value, HFONT font) {
    const auto old = SelectObject(dc, font);
    RECT r{0, 0, 0, 0};
    DrawTextW(dc, value.c_str(), int(value.size()), &r, DT_CALCRECT | DT_SINGLELINE | DT_HIDEPREFIX);
    SelectObject(dc, old);
    return {r.right - r.left, r.bottom - r.top};
}

void Figure::begin(Point start) {
    flat::GdipStartPathFigure(static_cast<gp::GpPath*>(path));
    current = start;
}

void Figure::line(Point to) {
    flat::GdipAddPathLine(static_cast<gp::GpPath*>(path), current.x, current.y, to.x, to.y);
    current = to;
}

void Figure::bezier(Point c1, Point c2, Point to) {
    flat::GdipAddPathBezier(static_cast<gp::GpPath*>(path), current.x, current.y, c1.x, c1.y, c2.x, c2.y, to.x, to.y);
    current = to;
}

void Figure::arc(Point to, float radius, bool clockwise) {
    const float dx = to.x - current.x, dy = to.y - current.y;
    const float chord = std::sqrt(dx * dx + dy * dy);
    if (chord < 1e-3f) return;
    const float r = std::max(radius, chord / 2);
    const float h = std::sqrt(std::max(0.f, r * r - chord * chord / 4));
    const float mx = (current.x + to.x) / 2, my = (current.y + to.y) / 2, nx = -dy / chord, ny = dx / chord;
    // GDI+ angles grow clockwise on screen; pick the centre that gives the shorter arc
    // in the requested direction.
    for (const float side : {1.f, -1.f}) {
        const float cx = mx + side * h * nx, cy = my + side * h * ny;
        const float start = std::atan2(current.y - cy, current.x - cx) * 180.f / pi;
        float sweep = std::atan2(to.y - cy, to.x - cx) * 180.f / pi - start;
        if (clockwise) { while (sweep < 0) sweep += 360; }
        else { while (sweep > 0) sweep -= 360; }
        if (std::fabs(sweep) <= 180.5f) {
            flat::GdipAddPathArc(static_cast<gp::GpPath*>(path), cx - r, cy - r, 2 * r, 2 * r, start, sweep);
            current = to;
            return;
        }
    }
    line(to);
}

void Figure::close() { flat::GdipClosePathFigure(static_cast<gp::GpPath*>(path)); }
void Figure::end() {}

Canvas::Canvas(HDC dc, const RECT& area) {
    if (area.right <= area.left || area.bottom <= area.top || !gdiplus_ready()) return;
    gp::GpGraphics* g = nullptr;
    if (flat::GdipCreateFromHDC(dc, &g) != gp::Ok) return;
    flat::GdipSetSmoothingMode(g, gp::SmoothingModeAntiAlias);
    // Half-pixel offset puts pixel edges on integer coordinates, so a filled RECT
    // covers exactly the pixels GDI would.
    flat::GdipSetPixelOffsetMode(g, gp::PixelOffsetModeHalf);
    graphics = g;
}

Canvas::~Canvas() { flush(); }

void Canvas::flush() {
    if (!graphics) return;
    auto* g = static_cast<gp::GpGraphics*>(graphics);
    flat::GdipFlush(g, gp::FlushIntentionSync);
    flat::GdipDeleteGraphics(g);
    graphics = nullptr;
}

void Canvas::round(const RECT& r, float radius, COLORREF fill_color, COLORREF edge, float width) {
    auto* g = static_cast<gp::GpGraphics*>(graphics);
    if (!g) return;
    if (fill_color != none) {
        Path shape;
        Brush brush(fill_color);
        rounded_figure(shape.handle, float(r.left), float(r.top), float(r.right), float(r.bottom), radius);
        flat::GdipFillPath(g, brush.handle, shape.handle);
    }
    if (edge != none) {
        Path shape;
        Pen pen(edge, width, false);
        const float inset = width / 2;
        rounded_figure(shape.handle, r.left + inset, r.top + inset, r.right - inset, r.bottom - inset,
                       std::max(0.f, radius - inset));
        flat::GdipDrawPath(g, pen.handle, shape.handle);
    }
}

void Canvas::round_gradient(const RECT& r, float radius, COLORREF top, COLORREF bottom, COLORREF edge) {
    auto* g = static_cast<gp::GpGraphics*>(graphics);
    if (!g) return;
    Path shape;
    Brush brush(float(r.top), float(r.bottom), top, bottom);
    rounded_figure(shape.handle, float(r.left), float(r.top), float(r.right), float(r.bottom), radius);
    flat::GdipFillPath(g, brush.handle, shape.handle);
    if (edge != none) round(r, radius, none, edge, 1.f);
}

void Canvas::circle(float cx, float cy, float radius, COLORREF fill_color, COLORREF edge, float width) {
    auto* g = static_cast<gp::GpGraphics*>(graphics);
    if (!g) return;
    if (fill_color != none) {
        Brush brush(fill_color);
        flat::GdipFillEllipse(g, brush.handle, cx - radius, cy - radius, radius * 2, radius * 2);
    }
    if (edge != none) {
        Pen pen(edge, width, false);
        const float inner = radius - width / 2;
        flat::GdipDrawEllipse(g, pen.handle, cx - inner, cy - inner, inner * 2, inner * 2);
    }
}

void Canvas::circle_gradient(float cx, float cy, float radius, COLORREF top, COLORREF bottom) {
    auto* g = static_cast<gp::GpGraphics*>(graphics);
    if (!g) return;
    Brush brush(cy - radius, cy + radius, top, bottom);
    flat::GdipFillEllipse(g, brush.handle, cx - radius, cy - radius, radius * 2, radius * 2);
}

void Canvas::line(float x1, float y1, float x2, float y2, COLORREF c, float width) {
    auto* g = static_cast<gp::GpGraphics*>(graphics);
    if (!g) return;
    Pen pen(c, width, true);
    flat::GdipDrawLine(g, pen.handle, x1, y1, x2, y2);
}

void Canvas::path(const RECT& box, const std::function<void(Figure&, float, float, float)>& build,
                  COLORREF stroke, float width, COLORREF fill_color) {
    auto* g = static_cast<gp::GpGraphics*>(graphics);
    if (!g) return;
    Path shape;
    if (!shape.handle) return;
    Figure figure(shape.handle);
    build(figure, float(box.left), float(box.top), float(box.right - box.left) / 16.f);
    if (fill_color != none) {
        Brush brush(fill_color);
        flat::GdipFillPath(g, brush.handle, shape.handle);
    }
    if (stroke != none) {
        Pen pen(stroke, width, true);
        flat::GdipDrawPath(g, pen.handle, shape.handle);
    }
}

void icon(Canvas& c, Icon kind, const RECT& box, COLORREF col, UINT dpi) {
    const float s = float(box.right - box.left) / 16.f, ox = float(box.left), oy = float(box.top);
    const auto P = [&](float x, float y) { return Point{ox + x * s, oy + y * s}; };
    const float w = std::max(1.f, scalef(1.3f, dpi));
    const auto stroke = [&](std::initializer_list<Point> points, bool closed = false, COLORREF fill_color = none) {
        c.path(box, [&](Figure& f, float, float, float) {
            auto it = points.begin();
            f.begin(*it);
            for (++it; it != points.end(); ++it) f.line(*it);
            if (closed || fill_color != none) f.close(); else f.end();
        }, col, w, fill_color);
    };
    const auto ring = [&](float x, float y, float r) { c.circle(ox + x * s, oy + y * s, r * s + w / 2, none, col, w); };
    const auto dot = [&](float x, float y, float r) { c.circle(ox + x * s, oy + y * s, r * s, col); };
    switch (kind) {
    case Icon::none: break;
    case Icon::song:
        dot(4.7f, 12.3f, 2.1f); dot(12.0f, 10.8f, 2.1f);
        stroke({P(6.7f, 12.1f), P(6.7f, 3.7f), P(13.9f, 2.3f), P(13.9f, 10.6f)});
        stroke({P(6.7f, 5.9f), P(13.9f, 4.5f)});
        break;
    case Icon::album:
        ring(8, 8, 6.2f); dot(8, 8, 1.6f);
        break;
    case Icon::artists:
        ring(6, 5.2f, 2.3f); ring(11.7f, 5.8f, 1.9f);
        c.path(box, [&](Figure& f, float, float, float) {
            f.begin(P(1.6f, 14));
            f.bezier(P(1.6f, 10.2f), P(10.4f, 10.2f), P(10.4f, 14));
            f.end();
            f.begin(P(11.6f, 9.6f));
            f.bezier(P(13.6f, 9.6f), P(14.8f, 11.2f), P(14.8f, 13.4f));
            f.end();
        }, col, w);
        break;
    case Icon::playlist:
        stroke({P(1.8f, 3.8f), P(10, 3.8f)}); stroke({P(1.8f, 7.6f), P(10, 7.6f)}); stroke({P(1.8f, 11.4f), P(7.4f, 11.4f)});
        stroke({P(13.8f, 12), P(13.8f, 4.6f), P(15.4f, 5.6f)});
        dot(12.2f, 12.2f, 1.9f);
        break;
    case Icon::folder:
        stroke({P(1.8f, 4), P(6.1f, 4), P(7.6f, 5.7f), P(14.2f, 5.7f), P(14.2f, 12.8f), P(1.8f, 12.8f)}, true);
        break;
    case Icon::device:
        c.path(box, [&](Figure& f, float, float, float) {
            f.begin(P(5, 2.4f));
            f.line(P(11, 2.4f)); f.arc(P(13.6f, 5), 2.6f * s, true);
            f.line(P(13.6f, 11)); f.arc(P(11, 13.6f), 2.6f * s, true);
            f.line(P(5, 13.6f)); f.arc(P(2.4f, 11), 2.6f * s, true);
            f.line(P(2.4f, 5)); f.arc(P(5, 2.4f), 2.6f * s, true);
            f.close();
        }, col, w);
        ring(8, 8, 2.6f);
        break;
    case Icon::search:
        ring(6.9f, 6.9f, 4.4f); stroke({P(10.4f, 10.4f), P(14, 14)});
        break;
    case Icon::play:
        stroke({P(5.2f, 3.2f), P(13, 8), P(5.2f, 12.8f)}, true, col);
        break;
    case Icon::pause:
        c.line(ox + 5 * s, oy + 3.6f * s, ox + 5 * s, oy + 12.4f * s, col, 2.6f * s);
        c.line(ox + 11 * s, oy + 3.6f * s, ox + 11 * s, oy + 12.4f * s, col, 2.6f * s);
        break;
    case Icon::chevron_down:
        stroke({P(3.8f, 6), P(8, 10.2f), P(12.2f, 6)});
        break;
    case Icon::chevron_left:
        stroke({P(10.2f, 3.6f), P(5.8f, 8), P(10.2f, 12.4f)});
        break;
    case Icon::itunes:
        ring(8, 8, 6.4f);
        stroke({P(9.6f, 10.6f), P(9.6f, 4.2f), P(11.8f, 5.4f)});
        dot(8.1f, 10.7f, 1.7f);
        break;
    case Icon::eject:
        stroke({P(3, 9), P(8, 3.8f), P(13, 9)}, true, col);
        stroke({P(3, 12.2f), P(13, 12.2f)});
        break;
    case Icon::sync:
        c.path(box, [&](Figure& f, float, float, float) {
            f.begin(P(13.2f, 7));
            f.arc(P(3.2f, 6.2f), 5.2f * s, false);
            f.end();
            f.begin(P(2.8f, 9));
            f.arc(P(12.8f, 9.8f), 5.2f * s, false);
            f.end();
        }, col, w);
        stroke({P(13.6f, 3.6f), P(13.2f, 7), P(9.9f, 6.3f)});
        stroke({P(2.4f, 12.4f), P(2.8f, 9), P(6.1f, 9.7f)});
        break;
    case Icon::add:
        stroke({P(8, 3), P(8, 13)}); stroke({P(3, 8), P(13, 8)});
        break;
    case Icon::chevron_right:
        stroke({P(6, 4), P(10, 8), P(6, 12)});
        break;
    case Icon::select_playlists:
        stroke({P(2, 5), P(4, 7), P(7, 3)});
        stroke({P(9, 5), P(14, 5)});
        stroke({P(2, 11), P(4, 13), P(7, 9)});
        stroke({P(9, 11), P(14, 11)});
        break;
    }
}

void check(Canvas& c, const RECT& box, bool checked, bool enabled, UINT dpi, COLORREF selected_fill) {
    const float size = float(std::min(box.right - box.left, box.bottom - box.top));
    const float cx = (box.left + box.right) / 2.f, cy = (box.top + box.bottom) / 2.f, k = size / 18.f;
    if (checked) {
        c.circle(cx, cy, size / 2, enabled ? selected_fill : RGB(178, 183, 190));
        c.path(box, [&](Figure& f, float, float, float) {
            f.begin({cx - 4.1f * k, cy + 0.2f * k});
            f.line({cx - 1.3f * k, cy + 2.9f * k});
            f.line({cx + 4.2f * k, cy - 2.9f * k});
            f.end();
        }, paper, std::max(1.4f, 1.9f * k));
    } else {
        c.circle(cx, cy, size / 2, paper, enabled ? RGB(158, 165, 174) : RGB(212, 215, 220), std::max(1.f, scalef(1.2f, dpi)));
    }
}

void shuffle(Canvas& c, const RECT& box) {
    const float size = float(box.right - box.left);
    const float cx = (box.left + box.right) / 2.f, cy = (box.top + box.bottom) / 2.f;
    // Brushed-aluminium body with a soft drop shadow.
    auto shadow = box;
    OffsetRect(&shadow, 0, std::max(1, int(size / 40)));
    c.round(shadow, size * 0.2f, RGB(222, 225, 229));
    c.round_gradient(box, size * 0.2f, RGB(245, 246, 248), RGB(196, 200, 206), RGB(170, 175, 182));
    auto bevel = box;
    InflateRect(&bevel, -std::max(1, int(size / 30)), -std::max(1, int(size / 30)));
    c.round(bevel, size * 0.18f, none, RGB(252, 252, 253), std::max(1.f, size / 64));
    // Control pad.
    c.circle(cx, cy, size * 0.345f, RGB(46, 49, 53));
    c.circle_gradient(cx, cy, size * 0.33f, RGB(98, 102, 108), RGB(58, 61, 66));
    c.circle(cx, cy, size * 0.135f, RGB(120, 125, 132));
    c.circle_gradient(cx, cy, size * 0.125f, RGB(236, 238, 241), RGB(196, 200, 205));
    const float mark = std::max(1.f, size * 0.022f), arm = size * 0.045f, ring = size * 0.235f;
    const COLORREF light = RGB(222, 225, 229);
    c.line(cx - arm, cy - ring, cx + arm, cy - ring, light, mark);
    c.line(cx, cy - ring - arm, cx, cy - ring + arm, light, mark);
    c.line(cx - arm, cy + ring, cx + arm, cy + ring, light, mark);
    const auto skip = [&](float x, float direction) {
        const float t = size * 0.03f;
        for (const float shift : {-t * 0.9f, t * 0.9f}) {
            c.path(box, [&](Figure& f, float, float, float) {
                f.begin({x + shift - t * direction, cy - t});
                f.line({x + shift + t * direction, cy});
                f.line({x + shift - t * direction, cy + t});
                f.close();
            }, none, 0, light);
        }
    };
    skip(cx - ring, -1.f);
    skip(cx + ring, 1.f);
    // Play/pause legend on the centre button.
    const float g = size * 0.028f;
    const COLORREF dark = RGB(78, 82, 88);
    c.path(box, [&](Figure& f, float, float, float) {
        f.begin({cx - 2.6f * g, cy - 1.4f * g});
        f.line({cx - 0.6f * g, cy});
        f.line({cx - 2.6f * g, cy + 1.4f * g});
        f.close();
    }, none, 0, dark);
    c.line(cx + 0.7f * g, cy - 1.3f * g, cx + 0.7f * g, cy + 1.3f * g, dark, std::max(0.8f, 0.7f * g));
    c.line(cx + 2.0f * g, cy - 1.3f * g, cx + 2.0f * g, cy + 1.3f * g, dark, std::max(0.8f, 0.7f * g));
}

unsigned item_state(const DRAWITEMSTRUCT& item) {
    unsigned state = normal;
    if (item.itemState & ODS_DISABLED) return disabled;
    if (item.itemState & ODS_SELECTED) state |= pressed;
    if ((item.itemState & ODS_FOCUS) && !(item.itemState & ODS_NOFOCUSRECT)) state |= focused;
    if (is_hot(item.hwndItem)) state |= hot;
    return state;
}

void button(HDC dc, const RECT& rect, const std::wstring& label, HFONT font, Tone tone, unsigned state,
            COLORREF backdrop, Icon glyph, UINT dpi) {
    HDC buffered = nullptr;
    const auto buffer = BeginBufferedPaint(dc, &rect, BPBF_TOPDOWNDIB, nullptr, &buffered);
    const auto draw = buffer ? buffered : dc;
    fill(draw, rect, backdrop);
    COLORREF background = paper, edge = border, label_color = ink;
    if (state & disabled) {
        background = tone == Tone::quiet ? backdrop : RGB(241, 242, 244);
        edge = tone == Tone::quiet ? none : RGB(229, 231, 234);
        label_color = faint;
    } else if (tone == Tone::primary) {
        background = (state & pressed) ? RGB(194, 212, 238) : (state & hot) ? RGB(206, 221, 243) : selection;
        edge = selection_edge;
        label_color = accent_ink;
    } else if (tone == Tone::secondary) {
        background = (state & pressed) ? RGB(226, 231, 238) : (state & hot) ? hover : paper;
        edge = (state & hot) ? RGB(190, 197, 206) : border;
    } else {
        background = (state & pressed) ? RGB(222, 229, 239) : (state & hot) ? hover : backdrop;
        edge = none;
        label_color = accent_ink;
    }
    const int height = rect.bottom - rect.top;
    const int glyph_size = glyph == Icon::none ? 0 : scale(15, dpi), gap = glyph == Icon::none ? 0 : scale(7, dpi);
    const auto extent = measure(draw, label, font);
    const int content = glyph_size + gap + extent.cx;
    const int left = std::max<int>(rect.left + scale(10, dpi), (rect.left + rect.right - content) / 2);
    {
        Canvas canvas(draw, rect);
        canvas.round(rect, height / 2.f, background, edge);
        if (state & focused) {
            auto ring = rect;
            canvas.round(ring, height / 2.f, none, accent, scalef(2.f, dpi));
        }
        if (glyph != Icon::none) {
            const int top = (rect.top + rect.bottom - glyph_size) / 2;
            icon(canvas, glyph, {left, top, left + glyph_size, top + glyph_size}, label_color, dpi);
        }
    }
    RECT label_box{left + glyph_size + gap, rect.top, rect.right - scale(8, dpi), rect.bottom};
    text(draw, label_box, label, font, label_color, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_HIDEPREFIX);
    if (buffer) EndBufferedPaint(buffer, TRUE);
}

void check_button(HDC dc, const RECT& rect, const std::wstring& label, HFONT font, bool checked, unsigned state,
                  COLORREF backdrop, UINT dpi) {
    HDC buffered = nullptr;
    const auto buffer = BeginBufferedPaint(dc, &rect, BPBF_TOPDOWNDIB, nullptr, &buffered);
    const auto draw = buffer ? buffered : dc;
    fill(draw, rect, backdrop);
    const int size = scale(18, dpi), top = (rect.top + rect.bottom - size) / 2;
    const auto extent = measure(draw, label, font);
    {
        Canvas canvas(draw, rect);
        if (state & focused) {
            RECT ring{rect.left, rect.top, std::min<int>(rect.right, rect.left + size + scale(16, dpi) + extent.cx),
                      rect.bottom};
            canvas.round(ring, scalef(6, dpi), none, accent, scalef(1.5f, dpi));
        }
        check(canvas, {rect.left + scale(3, dpi), top, rect.left + scale(3, dpi) + size, top + size}, checked,
              !(state & disabled), dpi);
    }
    RECT label_box{rect.left + size + scale(12, dpi), rect.top, rect.right, rect.bottom};
    text(draw, label_box, label, font, (state & disabled) ? faint : ink,
         DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_HIDEPREFIX);
    if (buffer) EndBufferedPaint(buffer, TRUE);
}

void track_hover(HWND control) { SetWindowSubclass(control, hover_proc, 1, 0); }
bool is_hot(HWND control) { return GetPropW(control, hot_property) != nullptr; }

void style_combo(HWND combo) { SetWindowSubclass(combo, combo_proc, 2, 0); }

void field(Canvas& canvas, const RECT& rect, bool is_focused, bool is_hot_state, UINT dpi) {
    const float radius = (rect.bottom - rect.top) / 2.f;
    canvas.round(rect, radius, paper, is_focused ? accent : is_hot_state ? RGB(176, 184, 194) : border,
                 is_focused ? scalef(1.5f, dpi) : 1.f);
}

void draw_combo_item(const DRAWITEMSTRUCT& item, HFONT font, UINT dpi) {
    if (int(item.itemID) < 0) return;
    const auto r = item.rcItem;
    fill(item.hDC, r, paper);
    if (item.itemState & ODS_SELECTED) {
        auto pill = r;
        InflateRect(&pill, -scale(3, dpi), -scale(1, dpi));
        Canvas canvas(item.hDC, r);
        canvas.round(pill, scalef(5, dpi), selection);
    }
    auto label = r;
    label.left += scale(11, dpi);
    label.right -= scale(8, dpi);
    text(item.hDC, label, combo_text(item.hwndItem, int(item.itemID)), font,
         (item.itemState & ODS_SELECTED) ? accent_ink : ink, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
}

void check_row(HDC dc, const RECT& rect, const Row& row, HFONT font, HFONT detail_font, COLORREF backdrop, UINT dpi) {
    fill(dc, rect, backdrop);
    const int indent = scale(4 + 18 * row.depth, dpi), size = scale(18, dpi);
    const int top = (rect.top + rect.bottom - size) / 2;
    {
        Canvas canvas(dc, rect);
        if (row.focused) {
            auto pill = rect;
            InflateRect(&pill, -scale(1, dpi), -scale(1, dpi));
            canvas.round(pill, scalef(6, dpi), hover);
        }
        const RECT box{rect.left + indent, top, rect.left + indent + size, top + size};
        if (row.checkable) check(canvas, box, row.checked, row.enabled, dpi);
        else icon(canvas, Icon::folder, box, muted, dpi);
    }
    const auto detail = measure(dc, row.detail, detail_font);
    RECT name{rect.left + indent + size + scale(12, dpi), rect.top, rect.right - detail.cx - scale(20, dpi), rect.bottom};
    text(dc, name, row.name, font, row.enabled ? (row.strong ? muted : ink) : faint,
         DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
    RECT info{rect.left, rect.top, rect.right - scale(10, dpi), rect.bottom};
    text(dc, info, row.detail, detail_font, muted, DT_SINGLELINE | DT_VCENTER | DT_RIGHT | DT_NOPREFIX);
}

HIMAGELIST row_metrics(UINT dpi, int height) {
    const int width = scale(30, dpi);
    const auto images = ImageList_Create(width, height, ILC_COLOR32, 2, 0);
    if (!images) return nullptr;
    BITMAPINFO info{};
    info.bmiHeader = {sizeof(BITMAPINFOHEADER), width, -height, 1, 32, BI_RGB};
    void* bits = nullptr;
    const auto bitmap = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (bitmap) {
        ImageList_Add(images, bitmap, nullptr);
        ImageList_Add(images, bitmap, nullptr);
        DeleteObject(bitmap);
    }
    return images;
}

LRESULT slider(NMCUSTOMDRAW& draw, HWND trackbar, UINT dpi) {
    if (draw.dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
    if (draw.dwDrawStage != CDDS_ITEMPREPAINT) return CDRF_DODEFAULT;
    if (draw.dwItemSpec == TBCD_TICS) return CDRF_SKIPDEFAULT;
    RECT client{}, thumb{}, channel{};
    GetClientRect(trackbar, &client);
    SendMessageW(trackbar, TBM_GETTHUMBRECT, 0, LPARAM(&thumb));
    SendMessageW(trackbar, TBM_GETCHANNELRECT, 0, LPARAM(&channel));
    const bool enabled = IsWindowEnabled(trackbar) != FALSE;
    const float cy = (client.top + client.bottom) / 2.f, cx = (thumb.left + thumb.right) / 2.f;
    if (draw.dwItemSpec == TBCD_CHANNEL) {
        fill(draw.hdc, client, paper);
        Canvas canvas(draw.hdc, client);
        const int half = scale(2, dpi);
        const RECT bar{channel.left, int(cy) - half, channel.right, int(cy) + half};
        canvas.round(bar, float(half), track);
        if (enabled && SendMessageW(trackbar, TBM_GETPOS, 0, 0) > 0) {
            RECT done = bar;
            done.right = int(cx);
            canvas.round(done, float(half), accent);
        }
        return CDRF_SKIPDEFAULT;
    }
    if (draw.dwItemSpec == TBCD_THUMB) {
        if (!enabled) return CDRF_SKIPDEFAULT;
        Canvas canvas(draw.hdc, client);
        const float radius = scalef(6.5f, dpi);
        canvas.circle(cx, cy + scalef(0.6f, dpi), radius + 0.6f, RGB(214, 218, 224));
        canvas.circle(cx, cy, radius, paper, (draw.uItemState & (CDIS_HOT | CDIS_SELECTED)) ? accent : RGB(176, 184, 194),
                      scalef(1.2f, dpi));
        return CDRF_SKIPDEFAULT;
    }
    return CDRF_DODEFAULT;
}

void style_header(HWND list, HFONT font) {
    RemoveWindowSubclass(list, list_proc, 3);
    SetWindowSubclass(list, list_proc, 3, DWORD_PTR(font));
    if (const auto header = ListView_GetHeader(list)) InvalidateRect(header, nullptr, TRUE);
}

void set_sort(HWND list, int column, bool ascending) {
    if (column < 0) RemovePropW(list, sort_property);
    else SetPropW(list, sort_property, HANDLE(INT_PTR(ascending ? column + 1 : -(column + 1))));
    if (const auto header = ListView_GetHeader(list)) InvalidateRect(header, nullptr, TRUE);
}

namespace {
constexpr wchar_t primary_property[] = L"visuals.primary";
constexpr wchar_t pad_x_property[] = L"visuals.padx";
constexpr wchar_t pad_y_property[] = L"visuals.pady";

std::wstring class_of(HWND h) {
    wchar_t name[32]{};
    GetClassNameW(h, name, 32);
    return name;
}

std::wstring window_text(HWND h) {
    std::wstring value(std::size_t(GetWindowTextLengthW(h)) + 1, L'\0');
    value.resize(std::size_t(GetWindowTextW(h, value.data(), int(value.size()))));
    return value;
}

RECT child_rect(HWND dialog, HWND child) {
    RECT r{};
    GetWindowRect(child, &r);
    MapWindowPoints(nullptr, dialog, reinterpret_cast<POINT*>(&r), 2);
    return r;
}

RECT frame_of(HWND dialog, HWND child) {
    auto r = child_rect(dialog, child);
    InflateRect(&r, int(INT_PTR(GetPropW(child, pad_x_property))), int(INT_PTR(GetPropW(child, pad_y_property))));
    return r;
}
}  // namespace

void dialog_init(HWND dialog, int primary_id, std::initializer_list<int> quiet_ids) {
    const auto dpi = window_dpi(dialog);
    const auto font = HFONT(SendMessageW(dialog, WM_GETFONT, 0, 0));
    for (auto child = GetWindow(dialog, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT)) {
        const auto kind = class_of(child);
        const auto style = GetWindowLongPtrW(child, GWL_STYLE);
        if (_wcsicmp(kind.c_str(), L"Button") == 0) {
            const auto type = style & BS_TYPEMASK;
            if (type != BS_PUSHBUTTON && type != BS_DEFPUSHBUTTON && type != BS_OWNERDRAW) continue;
            SetWindowLongPtrW(child, GWL_STYLE, (style & ~LONG_PTR(BS_TYPEMASK)) | BS_OWNERDRAW);
            const int id = GetDlgCtrlID(child);
            if (id == primary_id) SetPropW(child, primary_property, HANDLE(1));
            else if (std::find(quiet_ids.begin(), quiet_ids.end(), id) != quiet_ids.end())
                SetPropW(child, primary_property, HANDLE(2));
            track_hover(child);
            InvalidateRect(child, nullptr, TRUE);
        } else if (_wcsicmp(kind.c_str(), L"Edit") == 0 || _wcsicmp(kind.c_str(), L"ListBox") == 0 ||
                   _wcsicmp(kind.c_str(), WC_LISTVIEWW) == 0) {
            const bool edit = _wcsicmp(kind.c_str(), L"Edit") == 0;
            const auto frame = child_rect(dialog, child);
            SetWindowLongPtrW(child, GWL_STYLE, style & ~LONG_PTR(WS_BORDER));
            SetWindowLongPtrW(child, GWL_EXSTYLE, GetWindowLongPtrW(child, GWL_EXSTYLE) & ~LONG_PTR(WS_EX_CLIENTEDGE));
            int pad_x = scale(edit ? 10 : 4, dpi), pad_y = scale(4, dpi);
            if (edit) {
                const auto dc = GetDC(child);
                const auto height = measure(dc, L"Ag", font).cy;
                ReleaseDC(child, dc);
                pad_y = std::max<int>(scale(2, dpi), (frame.bottom - frame.top - height - scale(2, dpi)) / 2);
            }
            SetPropW(child, pad_x_property, HANDLE(INT_PTR(pad_x)));
            SetPropW(child, pad_y_property, HANDLE(INT_PTR(pad_y)));
            SetWindowPos(child, nullptr, frame.left + pad_x, frame.top + pad_y, frame.right - frame.left - 2 * pad_x,
                         frame.bottom - frame.top - 2 * pad_y, SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        }
    }
    // The surface paints around its children, never under them, so a focus ring repaint does
    // not wipe a list or an edit field that then has to paint itself again.
    SetWindowLongPtrW(dialog, GWL_STYLE, GetWindowLongPtrW(dialog, GWL_STYLE) | WS_CLIPCHILDREN);
    InvalidateRect(dialog, nullptr, FALSE);
}

bool dialog_message(HWND dialog, UINT msg, WPARAM wp, LPARAM lp, INT_PTR& result) {
    switch (msg) {
    case WM_CTLCOLORDLG: case WM_CTLCOLORSTATIC: case WM_CTLCOLOREDIT: case WM_CTLCOLORLISTBOX: case WM_CTLCOLORBTN:
        SetBkColor(HDC(wp), paper);
        SetTextColor(HDC(wp), msg == WM_CTLCOLORSTATIC && !IsWindowEnabled(HWND(lp)) ? faint : ink);
        result = INT_PTR(GetStockObject(WHITE_BRUSH));
        return true;
    case WM_MEASUREITEM: {
        auto& item = *reinterpret_cast<MEASUREITEMSTRUCT*>(lp);
        if (item.CtlType != ODT_LISTBOX) return false;
        item.itemHeight = UINT(scale(30, window_dpi(dialog)));
        result = TRUE;
        return true;
    }
    case WM_DRAWITEM: {
        const auto& item = *reinterpret_cast<DRAWITEMSTRUCT*>(lp);
        const auto dpi = window_dpi(dialog);
        const auto font = HFONT(SendMessageW(dialog, WM_GETFONT, 0, 0));
        if (item.CtlType == ODT_BUTTON) {
            const auto kind = INT_PTR(GetPropW(item.hwndItem, primary_property));
            button(item.hDC, item.rcItem, window_text(item.hwndItem), font,
                   kind == 1 ? Tone::primary : kind == 2 ? Tone::quiet : Tone::secondary, item_state(item), paper,
                   Icon::none, dpi);
        } else if (item.CtlType == ODT_LISTBOX) {
            if (int(item.itemID) < 0) return false;
            const auto length = SendMessageW(item.hwndItem, LB_GETTEXTLEN, item.itemID, 0);
            std::wstring label(std::size_t(std::max<LRESULT>(0, length)) + 1, L'\0');
            SendMessageW(item.hwndItem, LB_GETTEXT, item.itemID, LPARAM(label.data()));
            label.resize(std::size_t(std::max<LRESULT>(0, length)));
            Row row;
            row.name = label;
            row.checked = (item.itemState & ODS_SELECTED) != 0;
            row.focused = (item.itemState & ODS_FOCUS) != 0;
            check_row(item.hDC, item.rcItem, row, font, font, paper, dpi);
        } else return false;
        result = TRUE;
        return true;
    }
    case WM_COMMAND:
        if (lp && GetPropW(HWND(lp), pad_x_property) && (HIWORD(wp) == EN_SETFOCUS || HIWORD(wp) == EN_KILLFOCUS ||
            HIWORD(wp) == LBN_SETFOCUS || HIWORD(wp) == LBN_KILLFOCUS)) {
            auto frame = frame_of(dialog, HWND(lp));
            InflateRect(&frame, 2, 2);
            InvalidateRect(dialog, &frame, FALSE);
        }
        return false;
    case WM_NOTIFY: {
        const auto* hdr = reinterpret_cast<NMHDR*>(lp);
        if ((hdr->code == NM_SETFOCUS || hdr->code == NM_KILLFOCUS) && GetPropW(hdr->hwndFrom, pad_x_property)) {
            auto frame = frame_of(dialog, hdr->hwndFrom);
            InflateRect(&frame, 2, 2);
            InvalidateRect(dialog, &frame, FALSE);
        }
        return false;
    }
    case WM_ERASEBKGND:
        // WM_PAINT fills every pixel it is asked for; erasing first would show white frames.
        SetWindowLongPtrW(dialog, DWLP_MSGRESULT, 1);
        result = TRUE;
        return true;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        const auto target = BeginPaint(dialog, &ps);
        HDC buffered = nullptr;
        const auto buffer = BeginBufferedPaint(target, &ps.rcPaint, BPBF_TOPDOWNDIB, nullptr, &buffered);
        const auto dc = buffer ? buffered : target;
        RECT client{};
        GetClientRect(dialog, &client);
        fill(dc, client, paper);
        const auto dpi = window_dpi(dialog);
        {
            Canvas canvas(dc, client);
            for (auto child = GetWindow(dialog, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT)) {
                if (!GetPropW(child, pad_x_property) || !IsWindowVisible(child)) continue;
                const auto frame = frame_of(dialog, child);
                const bool focus = GetFocus() == child;
                if (_wcsicmp(class_of(child).c_str(), L"Edit") == 0) field(canvas, frame, focus, false, dpi);
                else canvas.round(frame, scalef(8, dpi), paper, focus ? accent : border, focus ? scalef(1.5f, dpi) : 1.f);
            }
        }
        if (buffer) EndBufferedPaint(buffer, TRUE);
        EndPaint(dialog, &ps);
        result = TRUE;
        return true;
    }
    case WM_DESTROY:
        for (auto child = GetWindow(dialog, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT)) {
            RemovePropW(child, primary_property);
            RemovePropW(child, pad_x_property);
            RemovePropW(child, pad_y_property);
        }
        return false;
    }
    return false;
}

void progress(Canvas& canvas, const RECT& rect, double fraction, COLORREF color) {
    const float radius = (rect.bottom - rect.top) / 2.f;
    canvas.round(rect, radius, track);
    if (fraction < 0) {
        const int width = rect.right - rect.left, segment = std::max(1, width / 3);
        const int offset = int((GetTickCount64() / 6) % std::uint64_t(width + segment)) - segment;
        RECT moving{std::max<int>(rect.left, rect.left + offset), rect.top,
                    std::min<int>(rect.right, rect.left + offset + segment), rect.bottom};
        if (moving.right > moving.left) canvas.round(moving, radius, color);
    } else if (fraction > 0) {
        RECT done = rect;
        done.right = rect.left + std::max(int(radius * 2), int((rect.right - rect.left) * std::min(1.0, fraction)));
        canvas.round(done, radius, color);
    }
}
}  // namespace visuals
