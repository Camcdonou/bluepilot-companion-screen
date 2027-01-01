// The startup screen: Tina wakes up in the dark, one light after the other.
#pragma once
#include "canvas.h"

constexpr float WAKE_LASTS = 2.6f, WAKE_FADES = 0.5f;  // seconds, the last of them fading into the app
void drawWaking(Canvas& c, float t);                   // over the app's own picture while that fades in
