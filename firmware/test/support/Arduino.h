#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

constexpr int HIGH = 1, LOW = 0, OUTPUT = 1, INPUT_PULLUP = 2, ADC_11db = 3;
extern uint32_t test_ms;
extern int test_pins[64];
extern int test_adc;
extern uint16_t test_duty;
inline uint32_t millis() { return test_ms; }
inline void delay(uint32_t ms) { test_ms += ms; }
inline void delayMicroseconds(uint32_t) {}
inline void pinMode(int, int) {}
inline int digitalRead(int pin) { return test_pins[pin]; }
inline void digitalWrite(int pin, int value) { test_pins[pin] = value; }
inline void ledcSetup(int, int, int) {}
inline void ledcAttachPin(int, int) {}
inline void ledcWrite(int, uint16_t duty) { test_duty = duty; }
inline void analogSetAttenuation(int) {}
inline void analogSetPinAttenuation(int, int) {}
inline void analogReadResolution(int) {}
inline int analogRead(int) { return test_adc; }
