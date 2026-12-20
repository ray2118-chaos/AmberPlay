// ============================================================================
//  overlay/OverlayNotification.cpp — the 2-stage slide-in notification banner
//  (355x74, top-right): accent rectangle slides in first, then the black text
//  rectangle over it leaving a 6px accent bar. Reusable for any capture flow.
// ============================================================================
#include "OverlayApp.h"

namespace ov {

void OverlayApp::RenderNotification(ImVec2 ws)
{
    if (notif.phase == NotifPhase::Idle) return;
    if (notif.phase == NotifPhase::Entering && time > notif.t0 + 0.48) notif.phase = NotifPhase::Visible;
    if (notif.phase == NotifPhase::Visible && time > notif.exitBlack) notif.phase = NotifPhase::Exiting;
    if (time >= notif.idleAt) { notif.phase = NotifPhase::Idle; return; }

    float redOff, blackOff;
    ComputeNotifOffsets(&redOff, &blackOff);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    float bw = S(355.0f), bh = S(74.0f), bar = S(6.0f);
    ImVec2 bmin(ws.x - bw, S(48.0f));                    // fixed top-12 right-0
    dl->PushClipRect(bmin, ImVec2(bmin.x + bw, bmin.y + bh), true);

    // accent rectangle (slides in first)
    float redX = bmin.x + bw * redOff;
    dl->AddRectFilled(ImVec2(redX, bmin.y), ImVec2(redX + bw, bmin.y + bh), pal.Accent);

    // black text rectangle (leaves the 6px accent bar on the left)
    float blackW = bw - bar;
    float blackX = bmin.x + bar + blackW * blackOff;
    dl->AddRectFilled(ImVec2(blackX, bmin.y), ImVec2(blackX + blackW, bmin.y + bh), pal.NotifBlack);

    // content rides with the black box: pl-18, icon, gap-16, pr-16
    float cy = bmin.y + bh * 0.5f;
    float ix = blackX + S(18.0f);
    if (notif.icon == NotifIcon::Screenshot)
        icons::Screenshot(dl, ImVec2(ix, cy - S(20.0f)), S(40.0f), pal.Accent, pal.NotifBlack);
    else if (notif.icon == NotifIcon::Replay)
        icons::Replay(dl, ImVec2(ix, cy - S(22.0f)), S(44.0f), pal.Accent, 9.0f, false);
    else
        icons::Record64(dl, ImVec2(ix, cy - S(22.0f)), S(44.0f), pal.Accent, 5.5f);

    float iconW = (notif.icon == NotifIcon::Screenshot) ? S(40.0f) : S(44.0f);
    float tx = ix + iconW + S(16.0f);
    float avail = (bmin.x + bw) - S(16.0f) - tx;
    DrawTextEllipsis(dl, ImVec2(tx, cy - FontSize(18.0f) * 0.5f), avail, notif.text, 18.0f,
                     pal.TextWhite, 400, false, -0.45f);

    dl->PopClipRect();
}

} // namespace ov
