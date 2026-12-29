#pragma once
#include "../sdk/blitzlink.hpp"
#include "plugin_manifest.hpp"
#include <filesystem>
#include <memory>
#include <vector>
#include <cstring>

namespace native_mods {
struct Plugin {
    std::wstring directory;
    BlitzLinkHostV1 host{};
    BlitzLinkCallbacksV1 callbacks{};
    HMODULE module{};
    bool started{};
    Plugin()=default;
    Plugin(const Plugin&)=delete;
    ~Plugin() {
        if(started && callbacks.onShutdown) callbacks.onShutdown();
        if(module) FreeLibrary(module);
    }
};

class Host {
    std::vector<std::unique_ptr<Plugin>> plugins;
    bool updating{};
public:
    ~Host() {
        while(!plugins.empty()) plugins.pop_back();
    }
    void start(const std::filesystem::path& path) {
        if(!path.is_absolute() || (path.filename()!=L"blitzlink.dll" &&
           declaredModule(path.parent_path())!=path))
            throw std::wstring(L"Invalid BlitzLink plugin path.");
        auto plugin=std::make_unique<Plugin>();
        plugin->directory=path.parent_path().wstring();
        plugin->host={sizeof(BlitzLinkHostV1),1,L"1.20.2.1",plugin->directory.c_str()};
        plugin->module=LoadLibraryExW(path.c_str(),nullptr,
            LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32);
        if(!plugin->module) {
            auto code=GetLastError();
            throw L"Cannot load x64 plugin (Windows error "+std::to_wstring(code)+L")\n"+path.wstring();
        }
        auto symbol=GetProcAddress(plugin->module,"BlitzLinkInitV1");
        if(!symbol) throw L"Missing BlitzLinkInitV1 export in\n"+path.wstring();
        BlitzLinkEntryV1 init{};
        static_assert(sizeof(init)==sizeof(symbol));
        std::memcpy(&init,&symbol,sizeof(init));
        if(!init(&plugin->host,&plugin->callbacks))
            throw L"Plugin declined initialization:\n"+path.wstring();
        plugin->started=true;
        plugins.push_back(std::move(plugin));
    }
    void fromLauncher() {
        constexpr auto key=L"BLITZLINK_NATIVE_V1";
        std::wstring paths(32768,0);
        DWORD n=GetEnvironmentVariableW(key,paths.data(),DWORD(paths.size()));
        if(!n) return;
        if(n>=paths.size()) throw std::wstring(L"Plugin list too long.");
        paths.resize(n);
        SetEnvironmentVariableW(key,nullptr);
        size_t pos=0;
        while(pos<paths.size()) {
            auto end=paths.find(L'|',pos);
            start(paths.substr(pos,end-pos));
            if(end==paths.npos) break;
            pos=end+1;
        }
    }
    void update(HWND game,HWND panel) {
        if(updating) return;
        updating=true;
        for(const auto& p:plugins)
            if(p->callbacks.onUpdate) p->callbacks.onUpdate(game,panel);
        updating=false;
    }
};
}
