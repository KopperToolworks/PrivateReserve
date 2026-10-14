#include "pace.h"

#include "store.h"

#include <cmath>
#include <cstdio>
#include <cstring>

namespace {
constexpr float kG = 9.80665f;
constexpr float kAMinG = 0.05f;
constexpr float kAMaxG = 0.25f;
constexpr float kVFrac = 0.65f;
constexpr float kCloseScale = 0.80f;
constexpr float kDefaultStrokeIn = 32.0f;

float clampf(float v, float lo, float hi) {
  if (v < lo) {
    return lo;
  }
  if (v > hi) {
    return hi;
  }
  return v;
}

float hermite(float t) {
  t = clampf(t, 0.0f, 1.0f);
  return t * t * (3.0f - 2.0f * t);
}
}  // namespace

uint8_t doorPaceU100() { return store.settings.door_pace; }

float doorPaceU() {
  return clampf(static_cast<float>(store.settings.door_pace) / 100.0f, 0.0f,
                1.0f);
}

float strokeInchesOrDefault() {
  if (store.cal.stroke_ok && store.settings.stroke_inches > 0.1f) {
    return store.settings.stroke_inches;
  }
  return kDefaultStrokeIn;
}

int32_t markerSpanCounts() {
  if (store.cal.close_marker_ok) {
    return store.cal.close_edge_counts < 0 ? -store.cal.close_edge_counts
                                           : store.cal.close_edge_counts;
  }
  return 0;
}

PaceLimits paceLimitsFor(float u, float stroke_in, bool closing) {
  u = clampf(u, 0.0f, 1.0f);
  const float un = powf(u, 1.3f);
  float a_g = kAMinG + un * (kAMaxG - kAMinG);
  if (a_g > kAMaxG) {
    a_g = kAMaxG;
  }
  const float a = a_g * kG;
  float S = stroke_in > 1.0f ? stroke_in : kDefaultStrokeIn;
  S *= 0.0254f;
  float v = kVFrac * sqrtf(a * S);
  const float v_motor = 0.35f;
  if (v > v_motor) {
    v = v_motor;
  }
  if (closing) {
    a_g *= kCloseScale;
    v *= kCloseScale;
  }
  const float a2 = a_g * kG;
  const float t_acc = v / a2;
  const float s_acc = 0.5f * a2 * t_acc * t_acc;
  float t;
  if (2.0f * s_acc >= S) {
    const float vp = sqrtf(a2 * S);
    t = 2.0f * vp / a2;
  } else {
    t = 2.0f * t_acc + (S - 2.0f * s_acc) / v;
  }
  PaceLimits o;
  o.a_g = a_g;
  o.v_in_s = v / 0.0254f;
  o.t_s = t;
  return o;
}

void paceGraph(float u, float stroke_in, bool closing, PaceSample* out, int n) {
  if (!out || n < 2) {
    return;
  }
  const PaceLimits lim = paceLimitsFor(u, stroke_in, closing);
  const float S = (stroke_in > 1.0f ? stroke_in : kDefaultStrokeIn) * 0.0254f;
  const float a = lim.a_g * kG;
  const float v = lim.v_in_s * 0.0254f;
  const float s_acc = (a > 1e-6f) ? (v * v) / (2.0f * a) : 0;
  const float v_scale = v > 1e-6f ? v : 1.0f;
  for (int i = 0; i < n; ++i) {
    const float sf = static_cast<float>(i) / static_cast<float>(n - 1);
    const float s = sf * S;
    float vv;
    if (s < s_acc) {
      const float t = (s_acc > 1e-9f) ? s / s_acc : 0;
      vv = v * hermite(t);
    } else if (s > S - s_acc) {
      const float t = (s_acc > 1e-9f) ? (S - s) / s_acc : 0;
      vv = v * hermite(t);
    } else {
      vv = v;
    }
    out[i].s_frac = sf;
    out[i].v_frac = clampf(vv / v_scale, 0.0f, 1.0f);
  }
}

uint16_t paceDutyForV(float v_in_s, float v_max, uint16_t dmin, uint16_t dmax) {
  if (v_max < 0.05f) {
    v_max = 0.05f;
  }
  float x = clampf(v_in_s / v_max, 0.0f, 1.0f);
  x = hermite(x);
  const float d = static_cast<float>(dmin) +
                  x * static_cast<float>(static_cast<int>(dmax) - dmin);
  return static_cast<uint16_t>(d + 0.5f);
}

float remainInches(int32_t remain_counts) {
  const int32_t spi = store.derivedStepsPerInch();
  if (spi <= 0 || remain_counts <= 0) {
    return 0;
  }
  return static_cast<float>(remain_counts) / static_cast<float>(spi);
}

int gcd16(int a, int b) {
  if (a < 0) {
    a = -a;
  }
  if (b < 0) {
    b = -b;
  }
  while (b) {
    const int t = a % b;
    a = b;
    b = t;
  }
  return a == 0 ? 1 : a;
}

void formatStrokeSixteenths(int32_t sixteenths, char* buf, int n) {
  if (!buf || n < 4) {
    return;
  }
  if (sixteenths < 0) {
    sixteenths = 0;
  }
  const int inches = sixteenths / 16;
  int k = sixteenths % 16;
  if (k == 0) {
    snprintf(buf, static_cast<size_t>(n), "%d\"", inches);
    return;
  }
  const int g = gcd16(k, 16);
  snprintf(buf, static_cast<size_t>(n), "%d\" %d/%d", inches, k / g, 16 / g);
}

int32_t snapInchesToSixteenths(float inches) {
  if (inches < 10.0f) {
    inches = 10.0f;
  }
  if (inches > 48.0f) {
    inches = 48.0f;
  }
  return static_cast<int32_t>(inches * 16.0f + 0.5f);
}
