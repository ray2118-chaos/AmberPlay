// ============================================================================
//  ovui/ovui.h — umbrella header for the reusable "Red Edition" UI toolkit
//
//  This directory is deliberately app-agnostic: drop it into any Dear ImGui
//  project (e.g. the screen-recorder this overlay will ship with) and you get
//  the flat GeForce-style design system: theme palettes, Inter/Roboto Mono
//  fonts, Tailwind-equivalent widgets and the full procedural icon set.
//
//    ov::LoadOverlayFonts(dpi, "assets/fonts");   // once, after CreateContext
//    ov::SetWidgetScale(dpi);
//    ov::SetFontProvider(&ov::OverlayFontFor);
//    ... then draw with ov::FlatBtn / ov::TickSlider / ov::SelectControl /
//        ov::PlayerSlider / ov::OnOffToggle / ov::icons::* ...
// ============================================================================
#pragma once
#include "Theme.h"
#include "Fonts.h"
#include "Anim.h"
#include "Widgets.h"
#include "Icons.h"
