#pragma once

// Shared visual language for the native UI (design/ui-reference-01 and -02).
// Shapes are anti-aliased with GDI+ on the CPU and text stays on GDI ClearType, so
// standard Win32 controls and custom painting share one look. GDI+ is used instead
// of Direct2D because a software Direct2D target loads WARP and Direct3D, which
// alone costs about 30 MB of idle memory.

#include <windows.h>
#include <commctrl.h>

#include <functional>
#include <memory>
#include <initializer_list>
#include <string>

namespace visuals {
inline constexpr COLORREF none = CLR_NONE;
inline constexpr COLORREF
    paper = RGB(255, 255, 255),      // content background
    sidebar = RGB(243, 245, 248),    // navigation column
    chrome = RGB(246, 247, 249),     // status bar and quiet bands
    ink = RGB(31, 35, 40),           // primary text
    muted = RGB(104, 112, 122),      // secondary text
    faint = RGB(160, 166, 174),      // disabled text and placeholders
    border = RGB(214, 218, 224),     // control outlines
    divider = RGB(229, 232, 236),    // section rules
    hover = RGB(236, 240, 245),      // hovered rows and buttons
    selection = RGB(219, 230, 246),  // selected navigation and primary buttons
    selection_edge = RGB(182, 202, 233),
    accent = RGB(94, 133, 196),      // capacity, focus and progress
    accent_ink = RGB(36, 72, 128),   // text on selection-coloured surfaces
    track = RGB(232, 235, 239),      // empty capacity and slider channels
    check_fill = RGB(32, 34, 38),    // selected round check
    success = RGB(38, 122, 62),
    warning = RGB(176, 84, 0);

inline int scale(int dip, UINT dpi) { return MulDiv(dip, int(dpi), 96); }
inline float scalef(float dip, UINT dpi) { return dip * float(dpi) / 96.f; }

void fill(HDC dc, const RECT& rect, COLORREF color);
void text(HDC dc, RECT rect, const std::wstring& value, HFONT font, COLORREF color, UINT format);
SIZE measure(HDC dc, const std::wstring& value, HFONT font);

struct Point { float x, y; };

// Collects the figures of one path in device pixels.
class Figure {
public:
    explicit Figure(void* path) : path(path) {}
    void begin(Point start);
    void line(Point to);
    void bezier(Point c1, Point c2, Point to);
    // Shorter circular arc from the current point; clockwise as seen on screen.
    void arc(Point to, float radius, bool clockwise);
    void close();  // closes the current figure
    void end();    // leaves the current figure open
private:
    void* path;
    Point current{};
};

// Anti-aliased painting on a GDI device context. Pixel edges lie on integer
// coordinates. Draw text with GDI after the canvas is destroyed or flushed.
class Canvas {
public:
    Canvas(HDC dc, const RECT& area);
    ~Canvas();
    Canvas(const Canvas&) = delete;
    Canvas& operator=(const Canvas&) = delete;
    explicit operator bool() const { return graphics != nullptr; }
    void flush();

    void round(const RECT& r, float radius, COLORREF fill, COLORREF edge = none, float width = 1.f);
    void round_gradient(const RECT& r, float radius, COLORREF top, COLORREF bottom, COLORREF edge = none);
    void circle(float cx, float cy, float radius, COLORREF fill, COLORREF edge = none, float width = 1.f);
    void circle_gradient(float cx, float cy, float radius, COLORREF top, COLORREF bottom);
    void line(float x1, float y1, float x2, float y2, COLORREF color, float width);
    // Builds one path; the callback receives box's origin and the scale of a 16 x 16 grid.
    void path(const RECT& box, const std::function<void(Figure&, float, float, float)>& build,
              COLORREF stroke, float width, COLORREF fill = none);

private:
    void* graphics = nullptr;
};

enum class Icon { none, song, album, artists, playlist, folder, device, search, play, pause, chevron_down,
                  chevron_left, itunes, eject, sync, add, chevron_right, select_playlists };
void icon(Canvas& canvas, Icon kind, const RECT& box, COLORREF color, UINT dpi);
void check(Canvas& canvas, const RECT& box, bool checked, bool enabled, UINT dpi, COLORREF selected_fill = check_fill);
void shuffle(Canvas& canvas, const RECT& box);

enum class Tone { primary, secondary, quiet };
enum State : unsigned { normal = 0, hot = 1, pressed = 2, focused = 4, disabled = 8 };
void button(HDC dc, const RECT& rect, const std::wstring& label, HFONT font, Tone tone, unsigned state,
            COLORREF backdrop, Icon glyph, UINT dpi);
// Owner-drawn checkbox drawn as a round check followed by its label.
void check_button(HDC dc, const RECT& rect, const std::wstring& label, HFONT font, bool checked, unsigned state,
                  COLORREF backdrop, UINT dpi);
unsigned item_state(const DRAWITEMSTRUCT& item);

// Hover tracking for owner-drawn buttons.
void track_hover(HWND control);
bool is_hot(HWND control);

// Rounded pill frame for a borderless edit or a drop-down list. The combo box is
// subclassed to paint its selection field; list items use draw_combo_item.
void style_combo(HWND combo);
void draw_combo_item(const DRAWITEMSTRUCT& item, HFONT font, UINT dpi);
void field(Canvas& canvas, const RECT& rect, bool focused, bool hot, UINT dpi);

// Checklist row used by the device playlists and the iTunes chooser.
struct Row {
    std::wstring name, detail;
    int depth = 0;
    bool checkable = true, checked = false, strong = false, focused = false, enabled = true;
};
void check_row(HDC dc, const RECT& rect, const Row& row, HFONT font, HFONT detail_font, COLORREF backdrop, UINT dpi);
HIMAGELIST row_metrics(UINT dpi, int height);

// For list and tree views whose custom draw paints each row across the whole client width
// (selection pill, chevrons, right-aligned details). The controls themselves invalidate only
// an item's own bounds and scroll pixels sideways when columns change, which leaves pieces of
// earlier rows behind; this widens every invalid rectangle to the full row and repaints the
// rows when the width changes. For a list view it also follows the hot item, which the
// control can change without repainting; draw hover with row_hot(), not CDIS_HOT.
void full_width_rows(HWND control);
bool row_hot(HWND list, int index);

// Trackbar NM_CUSTOMDRAW for the playback slider.
LRESULT slider(NMCUSTOMDRAW& draw, HWND trackbar, UINT dpi);
// Flat list-view header painting. Subclasses the list view so header custom draw arrives.
void style_header(HWND list, HFONT font);
void set_sort(HWND list, int column, bool ascending);

void progress(Canvas& canvas, const RECT& rect, double fraction, COLORREF color = accent);

// Restyles a resource dialog in the same language: white surface, pill buttons,
// rounded borderless edit fields and check-row list boxes (LBS_OWNERDRAWFIXED).
void dialog_init(HWND dialog, int primary_id, std::initializer_list<int> quiet_ids = {});
bool dialog_message(HWND dialog, UINT msg, WPARAM wp, LPARAM lp, INT_PTR& result);
}  // namespace visuals
