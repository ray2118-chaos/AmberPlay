// ============================================================================
//  icons.cpp — pixel-faithful procedural redraws of the SVG icons
// ============================================================================
#include "Icons.h"
#include <cmath>
#include <initializer_list>

#ifndef IM_PI
#define IM_PI 3.14159265358979323846f
#endif

namespace ov::icons {

static inline ImVec2 P(float x, float y) { return ImVec2(x, y); }

void Quad(ImDrawList* dl, ImVec2 a, ImVec2 b, ImVec2 c, ImVec2 d, ImU32 col)
{
    dl->AddQuadFilled(a, b, c, d, col);
}

void RingSegment(ImDrawList* dl, ImVec2 c, float r0, float r1, float a0, float a1, ImU32 col)
{
    // convex as long as (a1 - a0) <= PI
    ImVector<ImVec2> pts;
    const int seg = 16;
    for (int i = 0; i <= seg; i++)
    {
        float a = a0 + (a1 - a0) * (float)i / (float)seg;
        pts.push_back(ImVec2(c.x + cosf(a) * r1, c.y + sinf(a) * r1));
    }
    for (int i = seg; i >= 0; i--)
    {
        float a = a0 + (a1 - a0) * (float)i / (float)seg;
        pts.push_back(ImVec2(c.x + cosf(a) * r0, c.y + sinf(a) * r0));
    }
    dl->AddConvexPolyFilled(pts.Data, (int)pts.Size, col);
}

void ArcStroke(ImDrawList* dl, ImVec2 c, float r, float a0, float a1, float thickness, ImU32 col, int segments)
{
    if (a1 < a0) { float t = a0; a0 = a1; a1 = t; }
    const int seg = segments > 0 ? segments : 1;
    for (int i = 0; i <= seg; i++)            // one continuous path -> seamless stroke
    {
        float a = a0 + (a1 - a0) * (float)i / (float)seg;
        dl->PathLineTo(ImVec2(c.x + cosf(a) * r, c.y + sinf(a) * r));
    }
    dl->PathStroke(col, 0, thickness);
    dl->PathClear();
}

// ---------------------------------------------------------------------------
// Gallery (viewBox 64x64)
// ---------------------------------------------------------------------------
void Gallery(ImDrawList* dl, ImVec2 p, float size, ImU32 white, ImU32 dark, bool slats)
{
    const float s = size / 64.0f;
    // back film strip (skewed rect): M8 14 L42 10 L44 18 L10 22 Z
    Quad(dl,
        ImVec2(p.x + 8 * s,  p.y + 14 * s),
        ImVec2(p.x + 42 * s, p.y + 10 * s),
        ImVec2(p.x + 44 * s, p.y + 18 * s),
        ImVec2(p.x + 10 * s, p.y + 22 * s), white);
    if (slats)
    {
        // M14 13L18 21  M23 12L27 20  M32 11L36 19 (stroke 2.5 dark)
        const ImU32 d = dark;
        dl->PathLineTo(ImVec2(p.x + 14 * s, p.y + 13 * s)); dl->PathLineTo(ImVec2(p.x + 18 * s, p.y + 21 * s));
        dl->PathStroke(d, 0, 2.5f * s);
        dl->PathLineTo(ImVec2(p.x + 23 * s, p.y + 12 * s)); dl->PathLineTo(ImVec2(p.x + 27 * s, p.y + 20 * s));
        dl->PathStroke(d, 0, 2.5f * s);
        dl->PathLineTo(ImVec2(p.x + 32 * s, p.y + 11 * s)); dl->PathLineTo(ImVec2(p.x + 36 * s, p.y + 19 * s));
        dl->PathStroke(d, 0, 2.5f * s);
    }
    // front photo rect
    dl->AddRectFilled(ImVec2(p.x + 10 * s, p.y + 22 * s), ImVec2(p.x + 42 * s, p.y + 44 * s), white);
    // overlapping frame (dark fill + white 3px stroke)
    dl->AddRectFilled(ImVec2(p.x + 26 * s, p.y + 30 * s), ImVec2(p.x + 52 * s, p.y + 52 * s), dark);
    dl->AddRect(ImVec2(p.x + 26 * s, p.y + 30 * s), ImVec2(p.x + 52 * s, p.y + 52 * s), white, 0.0f, 0, 3.0f * s);
    // inner photo
    dl->AddRectFilled(ImVec2(p.x + 29 * s, p.y + 33 * s), ImVec2(p.x + 49 * s, p.y + 49 * s), white);
    // mountains
    dl->AddTriangleFilled(
        ImVec2(p.x + 31 * s, p.y + 47 * s), ImVec2(p.x + 37 * s, p.y + 39 * s),
        ImVec2(p.x + 42 * s, p.y + 45 * s), dark);
    dl->AddTriangleFilled(
        ImVec2(p.x + 42 * s, p.y + 45 * s), ImVec2(p.x + 45 * s, p.y + 41 * s),
        ImVec2(p.x + 48 * s, p.y + 47 * s), dark);
}

// ---------------------------------------------------------------------------
// Microphone (viewBox 24x24)
// ---------------------------------------------------------------------------
static void MicShape(ImDrawList* dl, ImVec2 origin, float scale, ImU32 white)
{
    // capsule (rounded rect 9,2 -> 15,14, r=3)
    dl->AddRectFilled(ImVec2(origin.x + 9 * scale, origin.y + 2 * scale),
                      ImVec2(origin.x + 15 * scale, origin.y + 14 * scale), white, 3 * scale);
    // stand: ring segments (outer r7 / inner r5.3, centre 12,11) split in two 90° pieces
    const ImVec2 c = ImVec2(origin.x + 12 * scale, origin.y + 11 * scale);
    const float rO = 7.0f * scale, rI = 5.3f * scale;
    RingSegment(dl, c, rI, rO, IM_PI * 0.5f, IM_PI, white);            // bottom-left quarter
    RingSegment(dl, c, rI, rO, 0.0f, IM_PI * 0.5f, white);             // bottom-right quarter
    // leg (11..13, 17.7..21)
    dl->AddRectFilled(ImVec2(origin.x + 11 * scale, origin.y + 17.7f * scale),
                      ImVec2(origin.x + 13 * scale, origin.y + 21 * scale), white);
}

void Mic(ImDrawList* dl, ImVec2 p, float size, ImU32 white, ImU32 dark, bool slashed,
         float darkSlashW, float whiteSlashW, bool baseRect)
{
    const float s = size / 24.0f;
    MicShape(dl, p, s, white);
    if (slashed)
    {
        dl->AddRectFilled(ImVec2(p.x + 8 * s, p.y + 20 * s), ImVec2(p.x + 16 * s, p.y + 22 * s), white, 1 * s);
        dl->PathLineTo(ImVec2(p.x + 4 * s, p.y + 20 * s));
        dl->PathLineTo(ImVec2(p.x + 20 * s, p.y + 4 * s));
        dl->PathStroke(dark, 0, darkSlashW * s);
        dl->PathLineTo(ImVec2(p.x + 4 * s, p.y + 20 * s));
        dl->PathLineTo(ImVec2(p.x + 20 * s, p.y + 4 * s));
        dl->PathStroke(white, 0, whiteSlashW * s);
    }
    else if (baseRect)
    {
        // base rect x8..16 y20..22 rx1 (part of the mic path in the HTML)
        dl->AddRectFilled(ImVec2(p.x + 8 * s, p.y + 20 * s), ImVec2(p.x + 16 * s, p.y + 22 * s), white, 1 * s);
    }
}

void MicPtt(ImDrawList* dl, ImVec2 p, float size, ImU32 white)
{
    // viewBox 28x24: mic scaled 5/6 offset (-1, 1/3), bracket rect + plus sign
    const float s = size / 24.0f;           // vertical unit
    MicShape(dl, ImVec2(p.x - 1.0f * s, p.y + 0.34f * s), s * (5.0f / 6.0f), white);
    // bracket: rect(17,6,8,7) rx1, stroke 1.8
    dl->AddRect(ImVec2(p.x + 17 * s, p.y + 6 * s), ImVec2(p.x + 25 * s, p.y + 13 * s), white, 1 * s, 0, 1.8f * s);
    // plus: M21 12v6  m-2-2h4
    dl->PathLineTo(ImVec2(p.x + 21 * s, p.y + 13 * s));
    dl->PathLineTo(ImVec2(p.x + 21 * s, p.y + 19 * s));
    dl->PathStroke(white, 0, 1.8f * s);
    dl->PathLineTo(ImVec2(p.x + 19 * s, p.y + 17 * s));
    dl->PathLineTo(ImVec2(p.x + 23 * s, p.y + 17 * s));
    dl->PathStroke(white, 0, 1.8f * s);
}

// ---------------------------------------------------------------------------
// Cameras
// ---------------------------------------------------------------------------
void CameraMain(ImDrawList* dl, ImVec2 p, float size, ImU32 white, ImU32 dark, bool slashed)
{
    const float s = size / 32.0f;
    dl->AddRectFilled(ImVec2(p.x + 4 * s, p.y + 10 * s), ImVec2(p.x + 21 * s, p.y + 22 * s), white, 1.5f * s);
    Quad(dl,
        ImVec2(p.x + 22 * s, p.y + 13 * s), ImVec2(p.x + 28 * s, p.y + 9.5f * s),
        ImVec2(p.x + 28 * s, p.y + 22.5f * s), ImVec2(p.x + 22 * s, p.y + 19 * s), white);
    if (slashed)
    {
        dl->PathLineTo(ImVec2(p.x + 7 * s, p.y + 25 * s));
        dl->PathLineTo(ImVec2(p.x + 24 * s, p.y + 7 * s));
        dl->PathStroke(dark, 0, 4.5f * s);
        dl->PathLineTo(ImVec2(p.x + 7 * s, p.y + 25 * s));
        dl->PathLineTo(ImVec2(p.x + 24 * s, p.y + 7 * s));
        dl->PathStroke(white, 0, 2.2f * s);
    }
}

void CameraSmall(ImDrawList* dl, ImVec2 p, float size, ImU32 white)
{
    // viewBox 28x20 — size is the width
    const float s = size / 28.0f;
    dl->AddRectFilled(ImVec2(p.x + 2 * s, p.y + 4 * s), ImVec2(p.x + 18 * s, p.y + 16 * s), white, 1.5f * s);
    Quad(dl,
        ImVec2(p.x + 19 * s, p.y + 7 * s), ImVec2(p.x + 25 * s, p.y + 4 * s),
        ImVec2(p.x + 25 * s, p.y + 16 * s), ImVec2(p.x + 19 * s, p.y + 13 * s), white);
}

void CameraTiny(ImDrawList* dl, ImVec2 p, float size, ImU32 white)
{
    // viewBox 24x24
    const float s = size / 24.0f;
    dl->AddRectFilled(ImVec2(p.x + 3 * s, p.y + 6 * s), ImVec2(p.x + 16 * s, p.y + 18 * s), white, 1.5f * s);
    Quad(dl,
        ImVec2(p.x + 17 * s, p.y + 9 * s), ImVec2(p.x + 22 * s, p.y + 6 * s),
        ImVec2(p.x + 22 * s, p.y + 18 * s), ImVec2(p.x + 17 * s, p.y + 15 * s), white);
}

// ---------------------------------------------------------------------------
// Gear (viewBox 24x24, Material-style)
// ---------------------------------------------------------------------------
void Gear(ImDrawList* dl, ImVec2 p, float size, ImU32 white)
{
    const float s = size / 24.0f;
    const ImVec2 c = ImVec2(p.x + 12 * s, p.y + 12 * s);
    // ring: r 3.6 .. 7.2 in 8 x 45-degree pieces (convex)
    for (int k = 0; k < 8; k++)
    {
        float a0 = (float)k * (IM_PI / 4.0f) - IM_PI / 8.0f;
        float a1 = a0 + IM_PI / 4.0f;
        RingSegment(dl, c, 3.6f * s, 7.2f * s, a0, a1, white);
    }
    // 8 teeth at 45-degree steps
    for (int k = 0; k < 8; k++)
    {
        float th = (float)k * (IM_PI / 4.0f);
        float b = 0.200f;   // base half-angle
        float t = 0.142f;   // tip half-angle
        float rB = 7.2f, rT = 9.72f;
        Quad(dl,
            ImVec2(c.x + cosf(th - b) * rB * s, c.y + sinf(th - b) * rB * s),
            ImVec2(c.x + cosf(th - t) * rT * s, c.y + sinf(th - t) * rT * s),
            ImVec2(c.x + cosf(th + t) * rT * s, c.y + sinf(th + t) * rT * s),
            ImVec2(c.x + cosf(th + b) * rB * s, c.y + sinf(th + b) * rB * s), white);
    }
}

// ---------------------------------------------------------------------------
// Instant Replay (viewBox 100x100)
// ---------------------------------------------------------------------------
void Replay(ImDrawList* dl, ImVec2 p, float size, ImU32 col, float stroke, bool hudVariant)
{
    const float s = size / 100.0f;
    const ImVec2 c = ImVec2(p.x + 50 * s, p.y + 50 * s);
    const float r = 31.0f;
    // centre dot r14
    dl->AddCircleFilled(c, 14 * s, col, 32);
    // left arc: from (46,80)[angle 1.703] counter... sweep 1.703 -> 4.548 (through PI)
    ArcStroke(dl, c, r * s, 1.703f, 4.548f, stroke * s, col);
    // right arc: -1.438 -> 1.406 (through 0)
    ArcStroke(dl, c, r * s, -1.438f, 1.406f, stroke * s, col);
    if (hudVariant)
    {
        // stroke 10 variant arrowheads: (40,7)(60,21)(40,32) / (60,93)(40,79)(60,68)
        dl->AddTriangleFilled(ImVec2(p.x + 40 * s, p.y + 7 * s), ImVec2(p.x + 60 * s, p.y + 21 * s), ImVec2(p.x + 40 * s, p.y + 32 * s), col);
        dl->AddTriangleFilled(ImVec2(p.x + 60 * s, p.y + 93 * s), ImVec2(p.x + 40 * s, p.y + 79 * s), ImVec2(p.x + 60 * s, p.y + 68 * s), col);
    }
    else
    {
        dl->AddTriangleFilled(ImVec2(p.x + 41 * s, p.y + 9 * s), ImVec2(p.x + 58 * s, p.y + 21 * s), ImVec2(p.x + 41 * s, p.y + 30 * s), col);
        dl->AddTriangleFilled(ImVec2(p.x + 59 * s, p.y + 91 * s), ImVec2(p.x + 42 * s, p.y + 79 * s), ImVec2(p.x + 59 * s, p.y + 70 * s), col);
    }
}

// ---------------------------------------------------------------------------
// Record
// ---------------------------------------------------------------------------
void Record100(ImDrawList* dl, ImVec2 p, float size, ImU32 col, float stroke)
{
    const float s = size / 100.0f;
    const ImVec2 c = ImVec2(p.x + 50 * s, p.y + 50 * s);
    dl->AddCircleFilled(c, 13.5f * s, col, 32);
    dl->AddCircleFilled(ImVec2(p.x + 49 * s, p.y + 80 * s), 6.5f * s, col, 20);
    ArcStroke(dl, c, 30 * s, 1.6038f, 2.0f * IM_PI, stroke * s, col, 40);
    dl->AddTriangleFilled(ImVec2(p.x + 71 * s, p.y + 47 * s), ImVec2(p.x + 91 * s, p.y + 47 * s), ImVec2(p.x + 81 * s, p.y + 62 * s), col);
}

void Record64(ImDrawList* dl, ImVec2 p, float size, ImU32 col, float stroke)
{
    const float s = size / 64.0f;
    const ImVec2 c = ImVec2(p.x + 32 * s, p.y + 32 * s);
    dl->AddCircleFilled(c, 8.5f * s, col, 24);
    dl->AddCircleFilled(ImVec2(p.x + 31 * s, p.y + 51 * s), 4 * s, col, 16);
    ArcStroke(dl, c, 19 * s, 1.6226f, 2.0f * IM_PI, stroke * s, col, 32);
    dl->AddTriangleFilled(ImVec2(p.x + 44 * s, p.y + 29 * s), ImVec2(p.x + 58 * s, p.y + 29 * s), ImVec2(p.x + 51 * s, p.y + 40 * s), col);
}

// ---------------------------------------------------------------------------
// Screenshot (viewBox 100x100)
// ---------------------------------------------------------------------------
void Screenshot(ImDrawList* dl, ImVec2 p, float size, ImU32 col, ImU32 dark)
{
    const float s = size / 100.0f;
    dl->AddRectFilled(ImVec2(p.x + 10 * s, p.y + 10 * s), ImVec2(p.x + 90 * s, p.y + 90 * s), col, 10 * s);
    dl->AddTriangleFilled(ImVec2(p.x + 20 * s, p.y + 74 * s), ImVec2(p.x + 40 * s, p.y + 52 * s), ImVec2(p.x + 56 * s, p.y + 74 * s), dark);
    dl->AddTriangleFilled(ImVec2(p.x + 44 * s, p.y + 74 * s), ImVec2(p.x + 65 * s, p.y + 42 * s), ImVec2(p.x + 84 * s, p.y + 74 * s), dark);
}

// ---------------------------------------------------------------------------
// Settings-home menu icons (viewBox 24x24)
// ---------------------------------------------------------------------------
void GeneralSliders(ImDrawList* dl, ImVec2 p, float size, ImU32 white, ImU32 cutout)
{
    const float s = size / 24.0f;
    const float th = 2.2f * s;
    const float r = 2.5f * s;

    struct Row { float y; float cx; };
    const Row rows[3] = {
        {  6.0f * s,  9.0f * s },
        { 12.0f * s, 15.0f * s },
        { 18.0f * s, 11.0f * s }
    };

    for (const auto& row : rows)
    {
        // 1. Left line segment
        dl->AddLine(ImVec2(p.x + 4.0f * s, p.y + row.y),
                    ImVec2(p.x + (row.cx - 2.4f * s), p.y + row.y),
                    white, th);

        // 2. Right line segment
        dl->AddLine(ImVec2(p.x + (row.cx + 2.4f * s), p.y + row.y),
                    ImVec2(p.x + 20.0f * s, p.y + row.y),
                    white, th);

        // 3. Inner cutout hole (ensures clear hole on any background)
        dl->AddCircleFilled(ImVec2(p.x + row.cx, p.y + row.y), 1.4f * s, cutout, 20);

        // 4. Outer ring (knob)
        dl->AddCircle(ImVec2(p.x + row.cx, p.y + row.y), r, white, 24, th);
    }
}

void Keyboard(ImDrawList* dl, ImVec2 p, float size, ImU32 white, ImU32 cutout)
{
    const float s = size / 24.0f;
    dl->AddRectFilled(ImVec2(p.x + 2 * s, p.y + 5 * s), ImVec2(p.x + 22 * s, p.y + 19 * s), white, 2 * s);
    struct K { float x, y, w, h; };
    const K keys[] = {
        {4,7,2,2},{7,7,2,2},{10,7,2,2},{13,7,2,2},{16,7,4,2},
        {4,10,3,2},{8,10,2,2},{11,10,2,2},{14,10,2,2},{17,10,3,2},
        {6,14,12,2}
    };
    for (const K& k : keys)
        dl->AddRectFilled(ImVec2(p.x + k.x * s, p.y + k.y * s), ImVec2(p.x + (k.x + k.w) * s, p.y + (k.y + k.h) * s), cutout);
}

void RecordingsMenu(ImDrawList* dl, ImVec2 p, float size, ImU32 white)
{
    const float s = size / 24.0f;
    const ImVec2 c = ImVec2(p.x + 12 * s, p.y + 12 * s);
    dl->AddCircleFilled(c, 3.5f * s, white, 20);
    // ring 0 -> 270deg (gap at top-right), stroke 2.5
    ArcStroke(dl, c, 8 * s, 0.0f, 4.712f, 2.5f * s, white, 28);
    // arrowhead (10,1)(15,4)(10,7)
    dl->AddTriangleFilled(ImVec2(p.x + 10 * s, p.y + 1 * s), ImVec2(p.x + 15 * s, p.y + 4 * s), ImVec2(p.x + 10 * s, p.y + 7 * s), white);
}

void HudMenu(ImDrawList* dl, ImVec2 p, float size, ImU32 white)
{
    const float s = size / 24.0f;
    dl->AddRect(ImVec2(p.x + 3 * s, p.y + 4 * s), ImVec2(p.x + 21 * s, p.y + 20 * s), white, 1.5f * s, 0, 2.0f * s);
    dl->AddRectFilled(ImVec2(p.x + 14 * s, p.y + 14 * s), ImVec2(p.x + 19 * s, p.y + 17.5f * s), white);
    dl->AddRectFilled(ImVec2(p.x + 5 * s, p.y + 6.5f * s), ImVec2(p.x + 9 * s, p.y + 8.5f * s),
                      (white & 0x00FFFFFFu) | 0x73000000u); // 45% alpha
}

void AudioBars(ImDrawList* dl, ImVec2 p, float size, ImU32 white)
{
    const float s = size / 24.0f;
    dl->AddRectFilled(ImVec2(p.x + 3 * s,  p.y + 12 * s), ImVec2(p.x + 6 * s,  p.y + 20 * s), white);
    dl->AddRectFilled(ImVec2(p.x + 7.5f * s, p.y + 6 * s), ImVec2(p.x + 10.5f * s, p.y + 20 * s), white);
    dl->AddRectFilled(ImVec2(p.x + 12 * s, p.y + 10 * s), ImVec2(p.x + 15 * s, p.y + 20 * s), white);
    dl->AddRectFilled(ImVec2(p.x + 16.5f * s, p.y + 4 * s), ImVec2(p.x + 19.5f * s, p.y + 20 * s), white);
}

void WarningTriangle(ImDrawList* dl, ImVec2 p, float size, ImU32 amber, ImU32 cutout)
{
    const float s = size / 24.0f;
    dl->AddTriangleFilled(ImVec2(p.x + 1 * s, p.y + 21 * s), ImVec2(p.x + 23 * s, p.y + 21 * s), ImVec2(p.x + 12 * s, p.y + 2 * s), amber);
    dl->AddRectFilled(ImVec2(p.x + 11 * s, p.y + 10 * s), ImVec2(p.x + 13 * s, p.y + 14 * s), cutout);
    dl->AddRectFilled(ImVec2(p.x + 11 * s, p.y + 16 * s), ImVec2(p.x + 13 * s, p.y + 18 * s), cutout);
}

void TilePerf(ImDrawList* dl, ImVec2 p, float size, ImU32 accent, ImU32 dark)
{
    const float s = size / 24.0f;
    dl->AddRectFilled(ImVec2(p.x + 3 * s, p.y + 3 * s), ImVec2(p.x + 21 * s, p.y + 21 * s), accent, 2 * s);
    dl->AddRectFilled(ImVec2(p.x + 6.5f * s, p.y + 12 * s), ImVec2(p.x + 8.7f * s, p.y + 17.5f * s), dark);
    dl->AddRectFilled(ImVec2(p.x + 10.8f * s, p.y + 8 * s), ImVec2(p.x + 13 * s, p.y + 17.5f * s), dark);
    dl->AddRectFilled(ImVec2(p.x + 15.1f * s, p.y + 10 * s), ImVec2(p.x + 17.3f * s, p.y + 17.5f * s), dark);
}

// ---------------------------------------------------------------------------
// Small glyphs
// ---------------------------------------------------------------------------
void PlayGlyph(ImDrawList* dl, ImVec2 p, float h, ImU32 col)
{
    // simple right-pointing triangle, height h
    dl->AddTriangleFilled(ImVec2(p.x, p.y), ImVec2(p.x, p.y + h), ImVec2(p.x + h * 0.9f, p.y + h * 0.5f), col);
}

void Magnifier(ImDrawList* dl, ImVec2 p, float size, ImU32 col)
{
    const float s = size / 24.0f;
    dl->AddCircle(ImVec2(p.x + 10 * s, p.y + 10 * s), 6.5f * s, col, 20, 2.0f * s);
    dl->PathLineTo(ImVec2(p.x + 15 * s, p.y + 15 * s));
    dl->PathLineTo(ImVec2(p.x + 20 * s, p.y + 20 * s));
    dl->PathStroke(col, 0, 2.0f * s);
}

void ChevronDown(ImDrawList* dl, ImVec2 c, float size, ImU32 col, float thickness)
{
    dl->PathLineTo(ImVec2(c.x - size * 0.5f, c.y - size * 0.22f));
    dl->PathLineTo(ImVec2(c.x, c.y + size * 0.28f));
    dl->PathLineTo(ImVec2(c.x + size * 0.5f, c.y - size * 0.22f));
    dl->PathStroke(col, 0, thickness);
}

// ---------------------------------------------------------------------------
// Gallery media-modal icons
// ---------------------------------------------------------------------------
void Clapperboard(ImDrawList* dl, ImVec2 p, float size, ImU32 col, ImU32 cutout)
{
    // Material "movie": rounded body + diagonal clapper notches on the top strip
    const float s = size / 24.0f;
    dl->AddRectFilled(ImVec2(p.x + 2 * s, p.y + 4 * s), ImVec2(p.x + 22 * s, p.y + 20 * s), col, 2 * s);
    for (int k = 0; k < 3; k++)
    {
        float tlx = p.x + (5.5f + 5.0f * k) * s;
        ImVec2 q[4] = {
            ImVec2(tlx,            p.y + 4 * s),
            ImVec2(tlx + 2.5f * s, p.y + 4 * s),
            ImVec2(tlx + 4.5f * s, p.y + 8 * s),
            ImVec2(tlx + 2.0f * s, p.y + 8 * s)
        };
        dl->AddConvexPolyFilled(q, 4, cutout);
    }
}

void PhotoImage(ImDrawList* dl, ImVec2 p, float size, ImU32 col, ImU32 cutout)
{
    // Material "image": stroked rounded frame + mountain polygon
    const float s = size / 24.0f;
    dl->AddRect(ImVec2(p.x + 3 * s, p.y + 3 * s), ImVec2(p.x + 21 * s, p.y + 21 * s), col, 2 * s, 0, 2.0f * s);
    dl->AddTriangleFilled(ImVec2(p.x + 5.5f * s, p.y + 18 * s), ImVec2(p.x + 9.0f * s, p.y + 13.2f * s),
                          ImVec2(p.x + 12.5f * s, p.y + 18 * s), col);
    dl->AddTriangleFilled(ImVec2(p.x + 10.8f * s, p.y + 18 * s), ImVec2(p.x + 14.5f * s, p.y + 11.8f * s),
                          ImVec2(p.x + 18.5f * s, p.y + 18 * s), col);
    (void)cutout;
}

void FolderOpen(ImDrawList* dl, ImVec2 p, float size, ImU32 col, float thickness)
{
    const float s = size / 24.0f;
    const float t = thickness > 0 ? (thickness * s) : (1.4f * s);

    // 1. Top tab: (2.5, 7.5) -> (2.5, 5.0) -> (8.0, 5.0) -> (10.5, 7.5)
    dl->PathClear();
    dl->PathLineTo(ImVec2(p.x + 2.5f * s, p.y + 7.5f * s));
    dl->PathLineTo(ImVec2(p.x + 2.5f * s, p.y + 5.0f * s));
    dl->PathLineTo(ImVec2(p.x + 8.0f * s, p.y + 5.0f * s));
    dl->PathLineTo(ImVec2(p.x + 10.5f * s, p.y + 7.5f * s));
    dl->PathStroke(col, 0, t);

    // 2. Folder main body: rounded rectangle from (2.5, 7.5) to (21.5, 19.5)
    dl->AddRect(ImVec2(p.x + 2.5f * s, p.y + 7.5f * s),
                ImVec2(p.x + 21.5f * s, p.y + 19.5f * s),
                col, 1.8f * s, 0, t);
}

void Trash(ImDrawList* dl, ImVec2 p, float size, ImU32 col, float thickness)
{
    const float s = size / 24.0f;
    const float t = thickness > 0 ? (thickness * s) : (1.4f * s);

    // 1. Horizontal lid line from x=3 to x=21 at y=6
    dl->AddLine(ImVec2(p.x + 3.0f * s, p.y + 6.0f * s),
                ImVec2(p.x + 21.0f * s, p.y + 6.0f * s),
                col, t);

    // 2. Handle on top of lid: (9, 6) -> (9, 3.5) -> (15, 3.5) -> (15, 6)
    dl->PathClear();
    dl->PathLineTo(ImVec2(p.x + 9.0f * s, p.y + 6.0f * s));
    dl->PathLineTo(ImVec2(p.x + 9.0f * s, p.y + 3.5f * s));
    dl->PathLineTo(ImVec2(p.x + 15.0f * s, p.y + 3.5f * s));
    dl->PathLineTo(ImVec2(p.x + 15.0f * s, p.y + 6.0f * s));
    dl->PathStroke(col, 0, t);

    // 3. Bin body: tapered wastebasket path
    dl->PathClear();
    dl->PathLineTo(ImVec2(p.x + 5.5f * s, p.y + 6.0f * s));
    dl->PathLineTo(ImVec2(p.x + 6.5f * s, p.y + 19.0f * s));
    dl->PathLineTo(ImVec2(p.x + 17.5f * s, p.y + 19.0f * s));
    dl->PathLineTo(ImVec2(p.x + 18.5f * s, p.y + 6.0f * s));
    dl->PathStroke(col, 0, t);

    // 4. Two vertical ribs inside the can:
    dl->AddLine(ImVec2(p.x + 10.0f * s, p.y + 9.5f * s),
                ImVec2(p.x + 10.0f * s, p.y + 16.0f * s),
                col, t);
    dl->AddLine(ImVec2(p.x + 14.0f * s, p.y + 9.5f * s),
                ImVec2(p.x + 14.0f * s, p.y + 16.0f * s),
                col, t);
}

void CloseX(ImDrawList* dl, ImVec2 p, float size, ImU32 col, float thickness)
{
    const float s = size / 24.0f;
    dl->PathLineTo(ImVec2(p.x + 18 * s, p.y + 6 * s));
    dl->PathLineTo(ImVec2(p.x + 6 * s,  p.y + 18 * s));
    dl->PathStroke(col, 0, thickness * s);
    dl->PathLineTo(ImVec2(p.x + 6 * s,  p.y + 6 * s));
    dl->PathLineTo(ImVec2(p.x + 18 * s, p.y + 18 * s));
    dl->PathStroke(col, 0, thickness * s);
    dl->PathClear();
}

void Speaker(ImDrawList* dl, ImVec2 p, float size, ImU32 col, float thickness)
{
    const float s = size / 24.0f;
    // polygon 11 5 6 9 2 9 2 15 6 15 11 19
    ImVec2 poly[6] = {
        ImVec2(p.x + 11 * s, p.y + 5 * s), ImVec2(p.x + 6 * s, p.y + 9 * s),
        ImVec2(p.x + 2 * s,  p.y + 9 * s), ImVec2(p.x + 2 * s, p.y + 15 * s),
        ImVec2(p.x + 6 * s,  p.y + 15 * s), ImVec2(p.x + 11 * s, p.y + 19 * s)
    };
    dl->AddConvexPolyFilled(poly, 6, col);
    const ImVec2 c(p.x + 11 * s, p.y + 12 * s);
    ArcStroke(dl, c, 5.75f * s, -0.663f, 0.663f, thickness * s, col);
    ArcStroke(dl, c, 10.75f * s, -0.730f, 0.730f, thickness * s, col);
}

void SpeakerMuted(ImDrawList* dl, ImVec2 p, float size, ImU32 col, float thickness)
{
    const float s = size / 24.0f;
    ImVec2 poly[6] = {
        ImVec2(p.x + 11 * s, p.y + 5 * s), ImVec2(p.x + 6 * s, p.y + 9 * s),
        ImVec2(p.x + 2 * s,  p.y + 9 * s), ImVec2(p.x + 2 * s, p.y + 15 * s),
        ImVec2(p.x + 6 * s,  p.y + 15 * s), ImVec2(p.x + 11 * s, p.y + 19 * s)
    };
    dl->AddConvexPolyFilled(poly, 6, col);
    dl->PathLineTo(ImVec2(p.x + 23 * s, p.y + 9 * s));
    dl->PathLineTo(ImVec2(p.x + 17 * s, p.y + 15 * s));
    dl->PathStroke(col, 0, thickness * s);
    dl->PathLineTo(ImVec2(p.x + 17 * s, p.y + 9 * s));
    dl->PathLineTo(ImVec2(p.x + 23 * s, p.y + 15 * s));
    dl->PathStroke(col, 0, thickness * s);
    dl->PathClear();
}

void ChevronLeft(ImDrawList* dl, ImVec2 c, float size, ImU32 col, float thickness)
{
    dl->PathLineTo(ImVec2(c.x + size * 0.25f, c.y - size * 0.25f));
    dl->PathLineTo(ImVec2(c.x - size * 0.25f, c.y));
    dl->PathLineTo(ImVec2(c.x + size * 0.25f, c.y + size * 0.25f));
    dl->PathStroke(col, 0, thickness);
    dl->PathClear();
}

void ChevronRight(ImDrawList* dl, ImVec2 c, float size, ImU32 col, float thickness)
{
    dl->PathLineTo(ImVec2(c.x - size * 0.25f, c.y - size * 0.25f));
    dl->PathLineTo(ImVec2(c.x + size * 0.25f, c.y));
    dl->PathLineTo(ImVec2(c.x - size * 0.25f, c.y + size * 0.25f));
    dl->PathStroke(col, 0, thickness);
    dl->PathClear();
}

void PlayTriangle(ImDrawList* dl, ImVec2 p, float size, ImU32 col)
{
    const float s = size / 24.0f;
    dl->AddTriangleFilled(ImVec2(p.x + 6 * s, p.y + 4 * s), ImVec2(p.x + 20 * s, p.y + 12 * s),
                          ImVec2(p.x + 6 * s, p.y + 20 * s), col);
}

void PauseBars(ImDrawList* dl, ImVec2 p, float size, ImU32 col)
{
    const float s = size / 24.0f;
    dl->AddRectFilled(ImVec2(p.x + 6 * s,  p.y + 4 * s), ImVec2(p.x + 10 * s, p.y + 20 * s), col);
    dl->AddRectFilled(ImVec2(p.x + 14 * s, p.y + 4 * s), ImVec2(p.x + 18 * s, p.y + 20 * s), col);
}

void CameraSmallOff(ImDrawList* dl, ImVec2 p, float w, ImU32 white, ImU32 dark)
{
    // viewBox 28x24 (dropdown "Off" entry)
    const float s = w / 28.0f;
    dl->AddRectFilled(ImVec2(p.x + 2 * s, p.y + 6 * s), ImVec2(p.x + 18 * s, p.y + 18 * s), white, 1.5f * s);
    Quad(dl,
        ImVec2(p.x + 19 * s, p.y + 9 * s), ImVec2(p.x + 25 * s, p.y + 6 * s),
        ImVec2(p.x + 25 * s, p.y + 18 * s), ImVec2(p.x + 19 * s, p.y + 15 * s), white);
    dl->PathLineTo(ImVec2(p.x + 3 * s, p.y + 21 * s));
    dl->PathLineTo(ImVec2(p.x + 23 * s, p.y + 3 * s));
    dl->PathStroke(dark, 0, 4.0f * s);
    dl->PathLineTo(ImVec2(p.x + 3 * s, p.y + 21 * s));
    dl->PathLineTo(ImVec2(p.x + 23 * s, p.y + 3 * s));
    dl->PathStroke(white, 0, 2.0f * s);
    dl->PathClear();
}

} // namespace ov::icons
