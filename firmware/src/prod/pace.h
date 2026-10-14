#pragma once

#include <stdint.h>

// Door pace: u in [0,1] maps peak g and cruise speed. Time is derived.
// Stroke S is marker-to-marker inches. Close uses 0.8x a and v.

struct PaceLimits {
  float a_g = 0.10f;
  float v_in_s = 4.0f;
  float t_s = 11.0f;
};

struct PaceSample {
  float s_frac;
  float v_frac;
};

constexpr int kPaceGraphN = 24;

uint8_t doorPaceU100();
float doorPaceU();
float strokeInchesOrDefault();
int32_t markerSpanCounts();
PaceLimits paceLimitsFor(float u, float stroke_in, bool closing);
void paceGraph(float u, float stroke_in, bool closing, PaceSample* out,
               int n);
uint16_t paceDutyForV(float v_in_s, float v_max, uint16_t dmin, uint16_t dmax);
float remainInches(int32_t remain_counts);
void formatStrokeSixteenths(int32_t sixteenths, char* buf, int n);
int32_t snapInchesToSixteenths(float inches);
int gcd16(int a, int b);
