// ============================================================================
//  widgets.cpp — implementation of the flat widget toolkit
// ============================================================================
#include "Widgets.h"
#include "Theme.h"
#include "Anim.h"
#include <cmath>
#include <cstring>
#include <cstdio>
#include <algorithm>

namespace ov {

// ---------------------------------------------------------------------------
// Global UI scale (DPI). Layout positions are pre-scaled by the app; internal
// widget constants are scaled here. Fonts scale via the font provider.
// ---------------------------------------------------------------------------
static float g_Scale = 1.0f;
void        SetWidgetScale(float s) { g_Scale = s > 0.05f ? s : 1.0f; }
static inline float W(float v) { return v * g_Scale; }

// ---------------------------------------------------------------------------
// Fonts
// ---------------------------------------------------------------------------
static FontProviderFn g_FontProvider = nullptr;
void SetFontProvider(FontProviderFn fn) { g_FontProvider = fn; }

ImFont* Font(float px, int weight, bool mono)
{
    if (g_FontProvider) return g_FontProvider(px, weight, mono);
    ImGuiIO& io = ImGui::GetIO();
    return io.Fonts->Fonts.Size ? io.Fonts->Fonts[0] : nullptr;
}

// Ascent+descent span per em (measured from the shipped TTFs' hhea tables):
// Inter = 1.21, Roboto Mono = 1.3188. ImGui 1.92+ treats the requested size as
// this span, so multiply the CSS em size by the factor.
static const float kSpanInter = 1.2100f;
static const float kSpanMono  = 1.3188f;

// Actual pixel size to pass to AddText/CalcTextSizeA (CSS px * UI scale * span).
// When fonts failed to load we fall back to the default font's baked size.
float FontPx(float px, bool mono)
{
    if (g_FontProvider == nullptr)
    {
        ImGuiIO& io = ImGui::GetIO();
        if (io.Fonts->Fonts.Size)
            return io.Fonts->Fonts[0]->LegacySize;
    }
    return px * g_Scale * (mono ? kSpanMono : kSpanInter);
}

float FontSize(float px, int weight, bool mono)
{
    (void)weight;
    return FontPx(px, mono);
}

// ---------------------------------------------------------------------------
// Text helpers
// ---------------------------------------------------------------------------
static void AddTextTracked(ImDrawList* dl, ImFont* font, float sizePx, ImVec2 pos, ImU32 col, const char* text, float tracking)
{
    if (!font) return;
    if (tracking == 0.0f) { dl->AddText(font, sizePx, pos, col, text); return; }
    const char* s = text;
    float x = pos.x;
    while (*s)
    {
        const char* e = s + 1;
        if ((unsigned char)*s >= 0x80) { while (*e && ((unsigned char)*e & 0xC0) == 0x80) e++; }
        char buf[8]; int n = (int)(e - s);
        if (n > 7) n = 7;
        for (int i = 0; i < n; i++) buf[i] = s[i];
        buf[n] = 0;
        dl->AddText(font, sizePx, ImVec2(x, pos.y), col, buf);
        x += font->CalcTextSizeA(sizePx, FLT_MAX, -1.0f, buf).x + tracking;
        s = e;
    }
}

ImVec2 TextSize(const char* text, float px, int weight, bool mono, float tracking)
{
    ImFont* f = Font(px, weight, mono);
    if (!f) return ImVec2(0, 0);
    float sizePx = FontPx(px, mono);
    ImVec2 sz = f->CalcTextSizeA(sizePx, FLT_MAX, -1.0f, text);
    if (tracking != 0.0f)
    {
        int glyphs = 0;
        for (const char* s = text; *s; )
        {
            const char* e = s + 1;
            if ((unsigned char)*s >= 0x80) { while (*e && ((unsigned char)*e & 0xC0) == 0x80) e++; }
            glyphs++;
            s = e;
        }
        if (glyphs > 1) sz.x += tracking * (float)(glyphs - 1);
    }
    return sz;
}

void DrawText(ImDrawList* dl, ImVec2 topLeft, const char* text, float px, ImU32 col, int weight, bool mono, float tracking)
{
    AddTextTracked(dl, Font(px, weight, mono), FontPx(px, mono), topLeft, col, text, tracking);
}

void DrawTextIn(ImDrawList* dl, ImVec2 boxMin, ImVec2 boxMax, const char* text, float px, ImU32 col,
                ImVec2 align, int weight, bool mono, float tracking)
{
    ImVec2 ts = TextSize(text, px, weight, mono, tracking);
    float x = boxMin.x + (boxMax.x - boxMin.x - ts.x) * align.x;
    float y = boxMin.y + (boxMax.y - boxMin.y - ts.y) * align.y;
    AddTextTracked(dl, Font(px, weight, mono), FontPx(px, mono), ImVec2(x, y), col, text, tracking);
}

void DrawLabelLine(ImDrawList* dl, ImVec2 pos, const char* text, float px, ImU32 col, int weight, bool mono)
{
    float lh = px * 1.5f;
    float gy = pos.y + (lh - px * 1.21f) * 0.5f;
    DrawText(dl, ImVec2(pos.x, gy), text, px, col, weight, mono);
}

void DrawTextEllipsis(ImDrawList* dl, ImVec2 topLeft, float maxWidth, const char* text, float px,
                      ImU32 col, int weight, bool mono, float tracking)
{
    ImFont* f = Font(px, weight, mono);
    if (!f) return;
    float sizePx = FontPx(px, mono);
    if (f->CalcTextSizeA(sizePx, FLT_MAX, -1.0f, text).x <= maxWidth)
    {
        AddTextTracked(dl, f, sizePx, topLeft, col, text, tracking);
        return;
    }
    float ell = f->CalcTextSizeA(sizePx, FLT_MAX, -1.0f, "...").x;
    float w = 0.0f;
    const char* s = text;
    const char* lastFit = text;
    while (*s)
    {
        const char* e = s + 1;
        if ((unsigned char)*s >= 0x80) { while (*e && ((unsigned char)*e & 0xC0) == 0x80) e++; }
        float cw = f->CalcTextSizeA(sizePx, FLT_MAX, -1.0f, s, e).x + tracking;
        if (w + cw + ell > maxWidth) break;
        w += cw;
        lastFit = e;
        s = e;
    }
    char buf[256];
    size_t n = (size_t)(lastFit - text);
    if (n > 250) n = 250;
    memcpy(buf, text, n);
    snprintf(buf + n, sizeof(buf) - n, "...");
    AddTextTracked(dl, f, sizePx, topLeft, col, buf, tracking);
}

// ---------------------------------------------------------------------------
// Hover fade
// ---------------------------------------------------------------------------
float HoverFade150()
{
    ImGuiID id = ImGui::GetItemID();
    ImGuiStorage* st = ImGui::GetStateStorage();
    float v = st->GetFloat(id, 0.0f);
    float target = ImGui::IsItemHovered() ? 1.0f : 0.0f;
    float step = ImGui::GetIO().DeltaTime / 0.150f;
    if (step > 1.0f) step = 1.0f;
    if (v < target) v = (target - v < step) ? target : v + step;
    else            v = (v - target < step) ? target : v - step;
    st->SetFloat(id, v);
    return v;
}

// ---------------------------------------------------------------------------
// FlatButton
// ---------------------------------------------------------------------------
bool FlatBtn(const char* id, ImVec2 pos, ImVec2 size, const BtnVisuals& v, const LabelSpec* label, bool interactable)
{
    ImGui::PushID(id);
    ImGui::SetCursorScreenPos(pos);
    bool clicked = false;
    float h = 0.0f;
    if (interactable)
    {
        ImGui::InvisibleButton("btn", size);
        clicked = ImGui::IsItemHovered() && ImGui::IsMouseReleased(ImGuiMouseButton_Left);
        if (v.bgHover != 0 || v.borderHover != 0)
            h = HoverFade150();
    }
    BtnVisuals blended = v;
    if (h > 0.0f)
    {
        if (v.bgHover != 0)          blended.bg = LerpColor(v.bg, v.bgHover, h);
        if (v.borderHover != 0 && v.borderHover != v.border)
            blended.border = LerpColor(v.border, v.borderHover, h);
    }
    DrawFlatPanel(ImGui::GetWindowDrawList(), pos, size, blended, label);
    ImGui::PopID();
    return clicked;
}


static inline float SnapF(float v) { return (float)(int)(v < 0.0f ? v - 0.5f : v + 0.5f); }
void CrispBorder(ImDrawList* dl, ImVec2 pos, ImVec2 size, float thickness, ImU32 col, float rounding)
{
    (void)rounding; // flat design — square corners like the CSS
    float t = (float)(int)(thickness + 0.5f);
    if (t < 1.0f) t = 1.0f;
    float x0 = SnapF(pos.x), y0 = SnapF(pos.y);
    float x1 = SnapF(pos.x + size.x), y1 = SnapF(pos.y + size.y);
    if (x1 - x0 < t * 2.0f || y1 - y0 < t * 2.0f) { dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y1), col); return; }
    dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y0 + t), col);                 // top
    dl->AddRectFilled(ImVec2(x0, y1 - t), ImVec2(x1, y1), col);                 // bottom
    dl->AddRectFilled(ImVec2(x0, y0 + t), ImVec2(x0 + t, y1 - t), col);         // left
    dl->AddRectFilled(ImVec2(x1 - t, y0 + t), ImVec2(x1, y1 - t), col);         // right
}

void DrawFlatPanel(ImDrawList* dl, ImVec2 pos, ImVec2 size, const BtnVisuals& v, const LabelSpec* label)
{
    ImVec2 bmax(pos.x + size.x, pos.y + size.y);
    if (v.bg != 0)
        dl->AddRectFilled(pos, bmax, v.bg, v.rounding);
    if (v.borderTh > 0.0f && v.border != 0)
        CrispBorder(dl, pos, size, v.borderTh, v.border);   // CSS border: fully inside the box
    if (label && label->text)
    {
        if (label->align.x == 0.0f)
        {
            ImVec2 ts = TextSize(label->text, label->px, label->weight, label->mono, label->tracking);
            float y = pos.y + (size.y - ts.y) * label->align.y;
            DrawText(dl, ImVec2(pos.x + label->padding.x, y), label->text, label->px, label->color,
                     label->weight, label->mono, label->tracking);
        }
        else
        {
            DrawTextIn(dl, pos, bmax, label->text, label->px, label->color, label->align,
                       label->weight, label->mono, label->tracking);
        }
    }
}

// ---------------------------------------------------------------------------
// TickSlider — geometry (logical px):
//   [ 15px thumb zone, track centre at 7.5 ]
//   [ 2px gap ] [ 10px ticks ]  (justify-between, 3px side insets)
//   [ 2px gap ] [ 13px numerals ]  (optional)
//   [ 4px gap ] [ 15px caption ]  (optional)
// ---------------------------------------------------------------------------
float TickSliderTrackY() { return W(17.0f); }

float TickSliderHeight(const TickSliderSpec& s)
{
    // baseline = track centre from the widget top (CSS text baseline of the
    // 2px input); ticks sit at baseline+2.5, numerals and caption follow.
    float baseline = s.baseline;
    float h = baseline + 12.5f;                       // ticks bottom
    if (s.tickLabels && s.tickLabelCount >= 2) h += 2.0f + 15.75f;   // numerals line box
    if (s.caption) h += 4.0f + 16.5f;                                 // caption (mt-1 + 11px*1.5)
    return W(h);
}

bool TickSlider(const char* id, ImVec2 pos, float width, int* value, const TickSliderSpec& s,
                ImU32 trackCol, ImU32 thumbCol, ImU32 accentCol, ImU32 tickCol, ImU32 numeralCol,
                bool interactable)
{
    ImGui::PushID(id);
    ImGui::SetCursorScreenPos(pos);
    if (interactable)
        ImGui::InvisibleButton("slider", ImVec2(width, W(15.0f)));
    else
        ImGui::Dummy(ImVec2(width, W(15.0f)));
    ImGuiIO& io = ImGui::GetIO();
    bool changed = false;

    // thumb colour fades to accent on hover/focus (CSS: 0.12s)
    ImGuiStorage* st = ImGui::GetStateStorage();
    ImGuiID hid = ImGui::GetID("hover");
    float hv = st->GetFloat(hid, 0.0f);
    float target = interactable && (ImGui::IsItemHovered() || ImGui::IsItemActive()) ? 1.0f : 0.0f;
    float stepH = io.DeltaTime / 0.120f;
    if (stepH > 1.0f) stepH = 1.0f;
    if (hv < target) hv = (target - hv < stepH) ? target : hv + stepH;
    else             hv = (hv - target < stepH) ? target : hv - stepH;
    st->SetFloat(hid, hv);

    bool interacting = interactable && (ImGui::IsItemActive() || (ImGui::IsItemHovered() && ImGui::IsMouseClicked(0)));
    if (interacting)
    {
        float t = (io.MousePos.x - pos.x) / width;
        if (t < 0.0f) t = 0.0f;
        if (t > 1.0f) t = 1.0f;
        int raw = s.vmin + (int)((s.vmax - s.vmin) * t + 0.5f);
        if (s.step > 1)
        {
            int k = (raw - s.vmin + s.step / 2) / s.step;
            raw = s.vmin + k * s.step;
        }
        if (raw < s.vmin) raw = s.vmin;
        if (raw > s.vmax) raw = s.vmax;
        if (raw != *value) { *value = raw; changed = true; }
    }

    ImDrawList* dl = ImGui::GetWindowDrawList();
    float cy = pos.y + W(s.baseline);                 // track centre (CSS baseline)
    // track (2px, pixel-snapped like the browser)
    int trackTop = (int)cy;
    dl->AddRectFilled(ImVec2(pos.x, (float)trackTop), ImVec2(pos.x + width, (float)(trackTop + 2)), trackCol);
    // thumb (8x15, centred on the track, x snapped)
    float t = (s.vmax > s.vmin) ? (float)(*value - s.vmin) / (float)(s.vmax - s.vmin) : 0.0f;
    float tx = pos.x + width * t;
    int txi = (int)(tx + 0.5f);
    ImU32 thumb = LerpColor(thumbCol, accentCol, hv);
    dl->AddRectFilled(ImVec2((float)txi - W(4.0f), (float)trackTop - W(6.5f)),
                      ImVec2((float)txi + W(4.0f), (float)trackTop + W(8.5f)), thumb, W(1.0f));

    // ticks (10px tall, 1px wide, x/y snapped)
    int ty = (int)(cy + W(2.5f) + 0.5f);
    int n = s.tickCount;
    if (n >= 2)
    {
        for (int i = 0; i < n; i++)
        {
            float t = s.tickValues
                ? (s.vmax > s.vmin ? (float)(s.tickValues[i] - s.vmin) / (float)(s.vmax - s.vmin) : 0.0f)
                : (float)i / (float)(n - 1);
            int x = (int)(pos.x + width * t + 0.5f);
            dl->AddRectFilled(ImVec2((float)x, (float)ty), ImVec2((float)(x + 1), (float)(ty + (int)W(10.0f))), tickCol);
        }
    }
    // numerals (justify-between, flush edges; glyph centred in a 15.75px line box)
    if (s.tickLabels && s.tickLabelCount >= 2)
    {
        float ny = ty + W(10.0f) + W(2.0f) + W(1.5f);
        for (int i = 0; i < s.tickLabelCount; i++)
        {
            ImVec2 tsz = TextSize(s.tickLabels[i], 10.5f);
            float t = s.tickValues
                ? (s.vmax > s.vmin ? (float)(s.tickValues[i] - s.vmin) / (float)(s.vmax - s.vmin) : 0.0f)
                : (float)i / (float)(s.tickLabelCount - 1);
            float x = pos.x + width * t - tsz.x * 0.5f;
            if (i == 0) x = pos.x;
            if (i == s.tickLabelCount - 1) x = pos.x + width - tsz.x;
            DrawText(dl, ImVec2(x, ny), s.tickLabels[i], 10.5f, numeralCol);
        }
        if (s.caption)
        {
            float py = ty + W(10.0f) + W(2.0f) + W(15.75f) + W(4.0f) + W(1.6f);
            float cw = TextSize(s.caption, 11.0f).x;
            DrawText(dl, ImVec2(pos.x + (width - cw) * 0.5f, py), s.caption, 11.0f, numeralCol);
        }
    }

    ImGui::PopID();
    return changed;
}

// ---------------------------------------------------------------------------
// OnOff toggle (74x34)
// ---------------------------------------------------------------------------
bool OnOffToggle(const char* id, ImVec2 pos, bool on, ImU32 accent)
{
    ImVec2 size(W(74.0f), W(34.0f));
    ImGui::PushID(id);
    ImGui::SetCursorScreenPos(pos);
    ImGui::InvisibleButton("tog", size);
    bool clicked = ImGui::IsItemHovered() && ImGui::IsMouseReleased(0);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(pos, ImVec2(pos.x + size.x, pos.y + size.y), IM_COL32(0x14, 0x17, 0x1a, 255));
    if (on)
    {
        CrispBorder(dl, pos, size, W(2.0f), accent);
        DrawTextIn(dl, pos, ImVec2(pos.x + size.x, pos.y + size.y), "On", 12.5f, IM_COL32_WHITE, ImVec2(0.5f, 0.5f), 600);
    }
    else
    {
        CrispBorder(dl, pos, size, W(1.0f), IM_COL32(0x34, 0x3b, 0x40, 255));
        DrawTextIn(dl, pos, ImVec2(pos.x + size.x, pos.y + size.y), "Off", 12.5f, IM_COL32(0x7c, 0x82, 0x85, 255), ImVec2(0.5f, 0.5f), 400);
    }
    ImGui::PopID();
    return clicked;
}

// ---------------------------------------------------------------------------
// Select control (closed state). NOTE: DrawSelectPopup must be called outside
// any window scope (it opens its own top-level window so it never gets
// clipped by the panel child windows and correctly blocks input below it).
// ---------------------------------------------------------------------------
bool SelectControl(const char* id, ImVec2 pos, ImVec2 size, const SelectOption* opts, int count,
                   int current, SelectPopupState* st, int which, ImU32 borderCol, ImU32 accentCol,
                   float textPx, bool interactable)
{
    ImGui::PushID(id);
    ImGui::SetCursorScreenPos(pos);
    if (interactable)
        ImGui::InvisibleButton("sel", size);
    else
        ImGui::Dummy(size);        // keep the cursor layout valid (1.93 assert)
    bool clicked = interactable && ImGui::IsItemHovered() && ImGui::IsMouseReleased(0);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(pos, ImVec2(pos.x + size.x, pos.y + size.y), IM_COL32(0x14, 0x17, 0x1a, 255));
    ImU32 effBorder = interactable ? borderCol : IM_COL32(0x2d, 0x33, 0x39, 255);
    CrispBorder(dl, pos, size, W(1.0f), effBorder);
    const char* label = "";
    for (int i = 0; i < count; i++) if (opts[i].value == current) label = opts[i].label;
    ImU32 textCol = interactable ? IM_COL32_WHITE : IM_COL32(0x6b, 0x72, 0x80, 255);
    DrawText(dl, ImVec2(pos.x + W(12.0f), pos.y + (size.y - FontSize(textPx)) * 0.5f), label, textPx, textCol);
    float cx = pos.x + size.x - W(18.0f), cy = pos.y + size.y * 0.5f;
    dl->PathLineTo(ImVec2(cx - W(5.0f), cy - W(2.5f)));
    dl->PathLineTo(ImVec2(cx, cy + W(2.5f)));
    dl->PathLineTo(ImVec2(cx + W(5.0f), cy - W(2.5f)));
    ImU32 chevronCol = interactable ? IM_COL32(0x9c, 0xa3, 0xaf, 255) : IM_COL32(0x4b, 0x55, 0x63, 255);
    dl->PathStroke(chevronCol, 0, W(1.8f));

    if (clicked)
    {
        if (st->open && st->which == which)
        {
            st->open = false;
            st->which = 0;
        }
        else
        {
            st->open = true;
            st->which = which;
            st->rectMin = ImVec2(pos.x, pos.y + size.y);
            st->rectMax = ImVec2(pos.x + size.x, pos.y + size.y + W(36.0f) * count + W(2.0f));
            st->hoveredIndex = -1;
        }
    }
    (void)accentCol;
    ImGui::PopID();
    return clicked;
}

int DrawSelectPopup(ImDrawList* dl, const SelectOption* opts, int count, int current,
                    SelectPopupState* st, ImU32 accentCol, float textPx)
{
    int clickedIdx = -1;
    if (!st->open) return -1;
    ImVec2 p = st->rectMin;
    float rowH = W(36.0f);
    float fullH = rowH * count + W(2.0f);
    float maxH = rowH * 8.0f + W(2.0f); // cap to 8 visible rows, scroll if longer
    float availH = ImGui::GetIO().DisplaySize.y - p.y - W(12.0f);
    if (availH > rowH * 3.0f && availH < maxH) maxH = availH;
    bool needsScroll = (fullH > maxH);
    ImVec2 sz(st->rectMax.x - st->rectMin.x, needsScroll ? maxH : fullH);

    // Outside click dismiss: if mouse clicked outside popup rectangle and outside triggering button
    if (ImGui::IsMouseClicked(0))
    {
        ImVec2 mp = ImGui::GetIO().MousePos;
        bool inPopup = (mp.x >= p.x && mp.x <= p.x + sz.x && mp.y >= p.y && mp.y <= p.y + sz.y);
        bool inTrigger = (mp.x >= p.x && mp.x <= p.x + sz.x && mp.y >= p.y - W(42.0f) && mp.y <= p.y);
        if (!inPopup && !inTrigger)
        {
            st->open = false;
            return -1;
        }
    }

    ImGui::PushID("selpop");
    ImGui::SetNextWindowPos(p);
    ImGui::SetNextWindowSize(sz);
    ImGui::SetNextWindowFocus();     // keep the popup plane above the panel child
    // NOTE: no NoBringToFrontOnFocus — the popup must stack above the panel child
    ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
        ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
        ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoCollapse;
    if (!needsScroll) flags |= ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    char idbuf[32];
    snprintf(idbuf, sizeof(idbuf), "selpop%d", st->which);
    if (ImGui::Begin(idbuf, nullptr, flags))
    {
        ImDrawList* d = ImGui::GetWindowDrawList();
        d->AddRectFilled(p, ImVec2(p.x + sz.x, p.y + sz.y), IM_COL32(0x06, 0x06, 0x08, 255));
        float scrollY = needsScroll ? ImGui::GetScrollY() : 0.0f;
        float itemW = sz.x - W(2.0f) - (needsScroll ? ImGui::GetStyle().ScrollbarSize : 0.0f);
        ImVec2 cpos(p.x + W(1.0f), p.y + W(1.0f));
        for (int i = 0; i < count; i++)
        {
            ImGui::PushID(i);
            ImVec2 rp = ImVec2(cpos.x, cpos.y + rowH * i - scrollY);
            ImGui::SetCursorPos(ImVec2(W(1.0f), W(1.0f) + rowH * i));
            bool btnClk = ImGui::InvisibleButton("opt", ImVec2(itemW, rowH));
            bool hov = ImGui::IsItemHovered();
            if (btnClk || (hov && ImGui::IsMouseReleased(0))) clickedIdx = i;
            if (hov) d->AddRectFilled(rp, ImVec2(rp.x + itemW, rp.y + rowH), IM_COL32(0x14, 0x17, 0x1a, 255));
            if (opts[i].value == current)
                CrispBorder(d, rp, ImVec2(itemW, rowH), W(2.0f), accentCol);
            else if (hov)
                CrispBorder(d, rp, ImVec2(itemW, rowH), W(1.0f), accentCol);
            DrawTextEllipsis(d, ImVec2(rp.x + W(12.0f), rp.y + (rowH - FontSize(textPx)) * 0.5f),
                             itemW - W(20.0f), opts[i].label, textPx,
                             opts[i].value == current ? IM_COL32_WHITE : IM_COL32(0xd1, 0xd5, 0xdb, 255));
            ImGui::PopID();
        }
        CrispBorder(ImGui::GetForegroundDrawList(), p, sz, W(1.0f), IM_COL32(255, 255, 255, 26));
        dl->AddRect(p, ImVec2(p.x + sz.x, p.y + sz.y), IM_COL32(0, 0, 0, 0)); // keep dl referenced
    }
    ImGui::End();
    ImGui::PopStyleVar();
    ImGui::PopID();
    return clickedIdx;
}

// ---------------------------------------------------------------------------
// Dashed rect
// ---------------------------------------------------------------------------
void DashedRect(ImDrawList* dl, ImVec2 a, ImVec2 b, ImU32 col, float thickness, float dashLen, float gapLen)
{
    float period = dashLen + gapLen;
    auto dashedLine = [&](ImVec2 p1, ImVec2 p2)
    {
        float len = sqrtf((p2.x - p1.x) * (p2.x - p1.x) + (p2.y - p1.y) * (p2.y - p1.y));
        if (len <= 0.0f) return;
        ImVec2 dir((p2.x - p1.x) / len, (p2.y - p1.y) / len);
        for (float d = 0.0f; d < len; d += period)
        {
            float e = d + dashLen; if (e > len) e = len;
            dl->PathLineTo(ImVec2(p1.x + dir.x * d, p1.y + dir.y * d));
            dl->PathLineTo(ImVec2(p1.x + dir.x * e, p1.y + dir.y * e));
            dl->PathStroke(col, 0, thickness);
        }
    };
    dashedLine(a, ImVec2(b.x, a.y));
    dashedLine(ImVec2(b.x, a.y), b);
    dashedLine(b, ImVec2(a.x, b.y));
    dashedLine(ImVec2(a.x, b.y), a);
}

// ---------------------------------------------------------------------------
// LockedDim — .locked-control equivalent (opacity .42 + no pointer events).
// Overlaying the backdrop colour at 58% alpha reproduces the CSS blend
// fg*0.42 + bg*0.58 exactly for any content drawn beneath it.
// ---------------------------------------------------------------------------
void LockedDim(ImDrawList* dl, ImVec2 a, ImVec2 b, ImU32 backdropCol)
{
    dl->AddRectFilled(a, b, WithAlpha(backdropCol, 148));
}

// ---------------------------------------------------------------------------
// CSS cubic-bezier(0.2, 0.8, 0.2, 1)
// ---------------------------------------------------------------------------
float CssEase2020_8_02_1(float x)
{
    if (x <= 0.0f) return 0.0f;
    if (x >= 1.0f) return 1.0f;
    const float x1 = 0.2f, y1 = 0.8f, x2 = 0.2f, y2 = 1.0f;
    float t = x;
    for (int i = 0; i < 8; i++)
    {
        float xt = 3.0f * (1 - t) * (1 - t) * t * x1 + 3.0f * (1 - t) * t * t * x2 + t * t * t - x;
        float dxt = 3.0f * (1 - t) * (1 - t) * x1 + 6.0f * (1 - t) * t * (x2 - x1) + 3.0f * t * t * (1 - x2);
        if (fabsf(dxt) < 1e-6f) break;
        t -= xt / dxt;
        if (t < 0.0f) t = 0.0f;
        if (t > 1.0f) t = 1.0f;
    }
    return 3.0f * (1 - t) * (1 - t) * t * y1 + 3.0f * (1 - t) * t * t * y2 + t * t * t;
}

// ---------------------------------------------------------------------------
// PlayerSlider — media player seekbar / volume (3px track + round accent thumb)
// ---------------------------------------------------------------------------
float PlayerSliderHeight() { return W(16.0f); }

bool PlayerSlider(const char* id, ImVec2 pos, float width, float* value01,
                  ImU32 trackCol, ImU32 accentCol, bool interactable, float hitH)
{
    ImGui::PushID(id);
    ImGui::SetCursorScreenPos(pos);
    if (interactable)
        ImGui::InvisibleButton("pslider", ImVec2(width, W(hitH)));
    ImGuiIO& io = ImGui::GetIO();
    bool changed = false;

    bool interacting = interactable && (ImGui::IsItemActive() ||
                      (ImGui::IsItemHovered() && ImGui::IsMouseClicked(0)));
    if (interacting)
    {
        float t = (io.MousePos.x - pos.x) / width;
        if (t < 0.0f) t = 0.0f;
        if (t > 1.0f) t = 1.0f;
        if (t != *value01) { *value01 = t; changed = true; }
    }

    ImDrawList* dl = ImGui::GetWindowDrawList();
    float cy = pos.y + W(hitH) * 0.5f;
    int trackTop = (int)(cy - W(1.5f) + 0.5f);
    // track (3px, radius 2)
    dl->AddRectFilled(ImVec2(pos.x, (float)trackTop), ImVec2(pos.x + width, (float)(trackTop + 3)),
                      trackCol, W(2.0f));
    // accent fill (square ends at the joint, like the CSS linear-gradient fill)
    float t = Clamp01(*value01);
    if (t > 0.0f)
    {
        int fillW = (int)(width * t + 0.5f);
        dl->AddRectFilled(ImVec2(pos.x, (float)trackTop), ImVec2(pos.x + fillW, (float)(trackTop + 3)),
                          accentCol, W(2.0f));
    }
    // thumb (12px circle, accent)
    int tx = (int)(pos.x + width * t + 0.5f);
    dl->AddCircleFilled(ImVec2((float)tx, cy), W(6.0f), accentCol, 20);

    ImGui::PopID();
    return changed;
}

// ---------------------------------------------------------------------------
// PositionSlider — continuous solid slider with circular thumb (0.0 .. 1.0)
// ---------------------------------------------------------------------------
bool PositionSlider(const char* id, ImVec2 pos, float width, float* value01,
                    ImU32 trackCol, ImU32 accentCol, bool interactable)
{
    float rowH = W(20.0f);
    float cy = pos.y + rowH * 0.5f;
    float hitH = W(14.0f);
    ImGui::PushID(id);
    ImGui::SetCursorScreenPos(ImVec2(pos.x, cy - hitH * 0.5f));
    if (interactable)
        ImGui::InvisibleButton("pos_slider", ImVec2(width, hitH));
    ImGuiIO& io = ImGui::GetIO();
    bool changed = false;

    bool interacting = interactable && (ImGui::IsItemActive() ||
                      (ImGui::IsItemHovered() && ImGui::IsMouseClicked(0)));
    if (interacting)
    {
        float t = (io.MousePos.x - pos.x) / width;
        t = std::clamp(t, 0.0f, 1.0f);
        if (t != *value01) { *value01 = t; changed = true; }
    }

    ImDrawList* dl = ImGui::GetWindowDrawList();
    float t = std::clamp(*value01, 0.0f, 1.0f);
    float thumbX = pos.x + width * t;

    // Continuous solid track (gray background)
    dl->AddRectFilled(ImVec2(pos.x, cy - W(1.0f)), ImVec2(pos.x + width, cy + W(1.0f)), trackCol, W(1.0f));

    // Continuous filled accent line up to thumb
    if (thumbX > pos.x)
    {
        dl->AddRectFilled(ImVec2(pos.x, cy - W(1.0f)), ImVec2(thumbX, cy + W(1.0f)), accentCol, W(1.0f));
    }

    // Thumb: solid accent circle
    dl->AddCircleFilled(ImVec2(thumbX, cy), W(6.5f), accentCol, 24);

    ImGui::PopID();
    return changed;
}

// ---------------------------------------------------------------------------
// ValueBox — small text field (auto-segment value input)
// ---------------------------------------------------------------------------
bool ValueBox(const char* id, ImVec2 pos, ImVec2 size, char* buf, int bufSize,
              ImU32 bgCol, ImU32 borderCol, ImU32 textCol, float textPx)
{
    ImGui::PushID(id);
    ImGui::SetCursorScreenPos(pos);
    ImGui::PushStyleColor(ImGuiCol_FrameBg, bgCol);
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, bgCol);
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, bgCol);
    ImGui::PushStyleColor(ImGuiCol_Text, textCol);
    ImGui::PushStyleColor(ImGuiCol_Border, borderCol);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(W(12.0f), (size.y - FontSize(textPx)) * 0.5f - W(1.0f)));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, W(1.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 0.0f);
    ImGui::SetNextItemWidth(size.x);
    ImGui::PushFont(Font(textPx, 400, true), FontPx(textPx, true));
    bool changed = ImGui::InputText("##val", buf, bufSize);
    ImGui::PopFont();
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor(5);
    ImGui::PopID();
    return changed;
}

} // namespace ov
