#pragma once
#include <stdint.h>
#include <windows.h>

// Windows x64 ABI. Never pass C++ objects or exceptions across the DLL boundary.
struct BlitzLinkHostV1 {
    uint32_t size;
    uint32_t abi;
    const wchar_t* gameVersion;
    const wchar_t* pluginDirectory;
};
struct BlitzLinkCallbacksV1 {
    void (*onUpdate)(HWND gameWindow, HWND panelWindow);
    void (*onShutdown)();
};
using BlitzLinkEntryV1=int (*)(const BlitzLinkHostV1*,BlitzLinkCallbacksV1*);
#define BLITZLINK_PLUGIN_V1 extern "C" __declspec(dllexport) int BlitzLinkInitV1
