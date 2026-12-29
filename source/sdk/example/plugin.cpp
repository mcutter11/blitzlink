#include "../blitzlink.hpp"

namespace {
HWND lastPanel{};
void update(HWND,HWND panel) {
    if(panel && panel!=lastPanel) {
        SetWindowTextW(panel,L"BlitzLink | Native example active");
        lastPanel=panel;
    }
}
void shutdown() { lastPanel=nullptr; }
}

BLITZLINK_PLUGIN_V1(const BlitzLinkHostV1* host,BlitzLinkCallbacksV1* callbacks) {
    if(!host || host->abi!=1 || host->size<sizeof(*host) || !callbacks) return 0;
    callbacks->onUpdate=update;
    callbacks->onShutdown=shutdown;
    return 1;
}
