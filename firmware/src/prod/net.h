#pragma once

using NetBootStatus = void (*)(const char* status, const char* detail);
void netBegin(NetBootStatus status = nullptr);
void netLoop();
void webBegin();
void webLoop();
