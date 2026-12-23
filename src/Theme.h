// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
#pragma once

// Interface theme: 0 = follow the system (desktop's style and colours), 1 = light, 2 = dark.
// Light and dark use Qt's Fusion style, so they look the same on every desktop.
// The sketch canvas has its own colours (Edit -> Preferences).
namespace Theme {
void rememberSystem();          // call once, before the first apply()
void apply(int mode);
int saved();                    // from the settings
void save(int mode);
}
